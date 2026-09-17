#include "daemon/transfer_manager.h"

#include <QDateTime>
#include <QFileInfo>
#include <algorithm>
#include <thread>
#include <utility>

#include "dscc/transfer/file_transfer.h"
#include "dscc/transfer/transfer_types.h"

namespace daemon_rt {
namespace {

// 与 dvagent.v1.TransferProgress.Stage 取值一致。这里不引 proto 头文件：管理器
// 是纯业务层，不该依赖 gRPC 生成物。
constexpr int kStageCreatingRoom = 0;
constexpr int kStageWaitingPeer = 1;
constexpr int kStageConnecting = 2;
constexpr int kStageTransferring = 3;
constexpr int kStageFinished = 4;

int ToStage(dscc::transfer::Stage stage) {
  switch (stage) {
    case dscc::transfer::Stage::kCreatingRoom:
      return kStageCreatingRoom;
    case dscc::transfer::Stage::kWaitingPeer:
      return kStageWaitingPeer;
    case dscc::transfer::Stage::kConnecting:
      return kStageConnecting;
    case dscc::transfer::Stage::kTransferring:
      return kStageTransferring;
    case dscc::transfer::Stage::kFinished:
      return kStageFinished;
  }
  return kStageCreatingRoom;
}

}  // namespace

struct TransferManager::Transfer {
  std::string id;
  int direction = kTransferDirectionSend;
  QString file_path;
  QString domain_code;
  QString output_dir;  // 仅接收任务

  mutable std::mutex mutex;
  std::condition_variable cv;
  QString file_name;
  QString room_code;
  QString error;
  int stage = kStageCreatingRoom;
  uint64_t processed = 0;
  uint64_t total = 0;
  bool finished = false;
  bool ok = false;
  bool canceled = false;
  int64_t started_at = 0;
  int64_t finished_at = 0;
  uint64_t version = 1;

  // 传输对象由本结构持有：Cancel 要在别的线程上调它，而工作线程结束前它必须还活着。
  std::shared_ptr<dscc::transfer::FileTransfer> file_transfer;

  // 调用方须持有 mutex。
  TransferSnapshot SnapshotLocked() const {
    TransferSnapshot snapshot;
    snapshot.id = id;
    snapshot.direction = direction;
    snapshot.file_path = file_path;
    snapshot.output_dir = output_dir;
    snapshot.file_name = file_name;
    snapshot.room_code = room_code;
    snapshot.domain_code = domain_code;
    snapshot.stage = stage;
    snapshot.processed = processed;
    snapshot.total = total;
    snapshot.finished = finished;
    snapshot.ok = ok;
    snapshot.canceled = canceled;
    snapshot.error = error;
    snapshot.started_at = started_at;
    snapshot.finished_at = finished_at;
    snapshot.version = version;
    return snapshot;
  }
};

TransferManager& TransferManager::Instance() {
  static TransferManager manager;
  return manager;
}

void TransferManager::EvictLocked() {
  const int64_t now = QDateTime::currentSecsSinceEpoch();
  for (auto it = transfers_.begin(); it != transfers_.end();) {
    bool drop = false;
    {
      std::lock_guard<std::mutex> lock(it->second->mutex);
      drop = it->second->finished && it->second->finished_at != 0 &&
             now - it->second->finished_at > kRetainFinishedSeconds;
    }
    it = drop ? transfers_.erase(it) : std::next(it);
  }
}

void TransferManager::SetRecordSink(RecordSink sink) {
  std::lock_guard<std::mutex> lock(sink_mutex_);
  record_sink_ = std::move(sink);
}

void TransferManager::EmitRecord(const TransferRecordUpdate& update) const {
  RecordSink sink;
  {
    // 取出副本再调用：sink 内部要进 BridgeExecutor 阻塞等待，攥着锁调它会把
    // 后续所有流水写入串在同一把锁上。
    std::lock_guard<std::mutex> lock(sink_mutex_);
    sink = record_sink_;
  }
  if (sink) {
    sink(update);
  }
}

std::shared_ptr<TransferManager::Transfer> TransferManager::Admit(int direction, QString* error) {
  auto transfer = std::make_shared<Transfer>();
  std::lock_guard<std::mutex> lock(mutex_);
  EvictLocked();
  int active = 0;
  for (const auto& entry : transfers_) {
    std::lock_guard<std::mutex> entry_lock(entry.second->mutex);
    if (!entry.second->finished) {
      ++active;
    }
  }
  if (active >= kMaxConcurrent) {
    if (error != nullptr) {
      *error = QStringLiteral("并发传输数量已达上限，请等待正在进行的传输完成");
    }
    return nullptr;
  }
  transfer->id =
      "TR_" + std::to_string(QDateTime::currentSecsSinceEpoch()) + "_" + std::to_string(next_id_++);
  transfer->direction = direction;
  transfer->started_at = QDateTime::currentSecsSinceEpoch();
  transfers_[transfer->id] = transfer;
  return transfer;
}

std::string TransferManager::Start(const QString& file_path, const QString& domain_code,
                                   const QString& signaling_url, bool tls_insecure,
                                   QString* error) {
  const std::shared_ptr<Transfer> transfer = Admit(kTransferDirectionSend, error);
  if (transfer == nullptr) {
    return std::string();
  }
  TransferRecordUpdate record;
  {
    std::lock_guard<std::mutex> lock(transfer->mutex);
    transfer->file_path = file_path;
    transfer->domain_code = domain_code;
    transfer->file_name = QFileInfo(file_path).fileName();
    transfer->total = static_cast<uint64_t>(std::max<qint64>(0, QFileInfo(file_path).size()));

    // 先落一条「进行中」的流水：即便守护进程随后崩溃，用户也能看到这次传输发生过。
    // 收尾时按同一个 transfer_id 更新这一行（见 record_ops.cpp 的 Upsert）。
    record.transfer_id = QString::fromStdString(transfer->id);
    record.direction = kTransferDirectionSend;
    record.file_path = file_path;
    record.file_name = transfer->file_name;
    record.size = transfer->total;
    record.domain_code = domain_code;
    record.started_at = transfer->started_at;
    record.status = kTransferStatusRunning;
  }
  EmitRecord(record);

  Launch(transfer, signaling_url, tls_insecure);
  return transfer->id;
}

std::string TransferManager::StartReceive(const QString& room_code, const QString& output_dir,
                                          const QString& signaling_url, bool tls_insecure,
                                          QString* error) {
  const std::shared_ptr<Transfer> transfer = Admit(kTransferDirectionRecv, error);
  if (transfer == nullptr) {
    return std::string();
  }
  TransferRecordUpdate record;
  {
    std::lock_guard<std::mutex> lock(transfer->mutex);
    transfer->room_code = room_code;
    transfer->output_dir = output_dir;
    // 取件直接从「进房建连」起步：ReceiveFile 不会报 kCreatingRoom（取件码是给定的，
    // 不需要申请），停在「申请取件码中」会让人以为卡住了。
    transfer->stage = kStageConnecting;

    // 同发送端，先落一条「进行中」的流水。文件名与大小此刻还不知道——那要等对端把
    // file-list 发过来（on_file_begin），收尾时按同一个 transfer_id 补上。
    record.transfer_id = QString::fromStdString(transfer->id);
    record.direction = kTransferDirectionRecv;
    record.room_code = room_code;
    record.started_at = transfer->started_at;
    record.status = kTransferStatusRunning;
  }
  EmitRecord(record);

  Launch(transfer, signaling_url, tls_insecure);
  return transfer->id;
}

void TransferManager::Launch(const std::shared_ptr<Transfer>& transfer,
                             const QString& signaling_url, bool tls_insecure) {
  dscc::transfer::Config config;
  config.signaling_url = signaling_url.toStdString();
  config.tls_insecure = tls_insecure;
  transfer->file_transfer = std::make_shared<dscc::transfer::FileTransfer>(config);

  // 回调在 libdatachannel 的内部线程上触发，只更新共享状态并唤醒观察者。
  const auto bump = [transfer](const std::function<void()>& mutate) {
    {
      std::lock_guard<std::mutex> lock(transfer->mutex);
      mutate();
      ++transfer->version;
    }
    transfer->cv.notify_all();
  };

  dscc::transfer::Callbacks callbacks;
  // 接收端不装 on_room_code：取件码是调用方给的，进房之前就已经填好了。
  if (transfer->direction == kTransferDirectionSend) {
    callbacks.on_room_code = [transfer, bump](const std::string& room_code) {
      bump([&]() { transfer->room_code = QString::fromStdString(room_code); });
    };
  }
  callbacks.on_stage = [transfer, bump](dscc::transfer::Stage stage) {
    bump([&]() { transfer->stage = ToStage(stage); });
  };
  callbacks.on_file_begin = [transfer, bump](const dscc::transfer::FileMeta& meta) {
    bump([&]() {
      transfer->file_name = QString::fromStdString(meta.name);
      transfer->total = meta.size;
    });
  };
  callbacks.on_progress = [transfer, bump](uint64_t processed, uint64_t total) {
    bump([&]() {
      transfer->processed = processed;
      if (total != 0) {
        transfer->total = total;
      }
    });
  };

  // 工作线程持有 shared_ptr，因此传输对象与状态一定活到 SendFile/ReceiveFile 返回
  // 之后；detach 之后没有任何 RPC 生命周期能牵制它。
  std::thread([this, transfer, callbacks]() {
    const bool sending = transfer->direction == kTransferDirectionSend;
    // file_path / room_code / output_dir 在起跑前就已定稿、之后不再被回调改写，
    // 故这里可以不持锁读。
    const dscc::transfer::Result result =
        sending
            ? transfer->file_transfer->SendFile(transfer->file_path.toStdString(), callbacks)
            : transfer->file_transfer->ReceiveFile(transfer->room_code.toStdString(),
                                                   transfer->output_dir.toStdString(), callbacks);
    TransferRecordUpdate done;
    {
      std::lock_guard<std::mutex> lock(transfer->mutex);
      transfer->finished = true;
      transfer->finished_at = QDateTime::currentSecsSinceEpoch();
      transfer->stage = kStageFinished;
      transfer->ok = result.ok;
      if (!result.ok) {
        transfer->error = QString::fromStdString(result.error);
      }
      if (result.bytes != 0) {
        transfer->processed = result.bytes;
      }
      // 接收端的落盘路径只有传输结果知道：同名文件不会被覆盖，而是被追加
      // " (1)"、" (2)" 后缀，客户端拿目录加文件名拼不出来。
      if (!sending && !result.file_path.empty()) {
        transfer->file_path = QString::fromStdString(result.file_path);
      }
      ++transfer->version;

      done.transfer_id = QString::fromStdString(transfer->id);
      done.direction = transfer->direction;
      done.file_path = transfer->file_path;
      done.file_name = transfer->file_name;
      done.size = transfer->total;
      done.bytes = transfer->processed;
      done.room_code = transfer->room_code;
      done.domain_code = transfer->domain_code;
      done.started_at = transfer->started_at;
      done.finished_at = transfer->finished_at;
      done.status = result.ok
                        ? kTransferStatusOk
                        : (transfer->canceled ? kTransferStatusCanceled : kTransferStatusFailed);
      done.error = transfer->error;
    }
    // 先唤醒观察者再写流水：写流水要进 BridgeExecutor 排队，可能被一个正在跑的
    // 加密作业挡上几分钟，而 WatchTransfer 的订阅者此刻就该看到终态。
    transfer->cv.notify_all();
    EmitRecord(done);
  }).detach();
}

bool TransferManager::Watch(const std::string& id,
                            const std::function<bool(const TransferSnapshot&)>& on_update) {
  std::shared_ptr<Transfer> transfer;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = transfers_.find(id);
    if (it == transfers_.end()) {
      return false;
    }
    transfer = it->second;
  }

  uint64_t seen = 0;
  while (true) {
    TransferSnapshot snapshot;
    {
      std::unique_lock<std::mutex> lock(transfer->mutex);
      // 2s 超时兼作心跳：等待对端期间可以十分钟不动一个字节，而那正是反向代理和
      // 浏览器空闲计时器掐断 SSE 的时长。
      transfer->cv.wait_for(lock, std::chrono::seconds(2),
                            [&]() { return transfer->version != seen; });
      snapshot = transfer->SnapshotLocked();
      seen = snapshot.version;
    }
    if (!on_update(snapshot)) {
      // 观察者走了——只是不看了，传输继续。
      return true;
    }
    if (snapshot.finished) {
      return true;
    }
  }
}

bool TransferManager::Cancel(const std::string& id) {
  std::shared_ptr<Transfer> transfer;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = transfers_.find(id);
    if (it == transfers_.end()) {
      return false;
    }
    transfer = it->second;
  }
  std::shared_ptr<dscc::transfer::FileTransfer> file_transfer;
  {
    std::lock_guard<std::mutex> lock(transfer->mutex);
    if (transfer->finished) {
      return true;  // 已经结束，取消是空操作
    }
    transfer->canceled = true;
    ++transfer->version;
    file_transfer = transfer->file_transfer;
  }
  // Cancel 是线程安全的，会唤醒阻塞中的 SendFile/ReceiveFile，后者从正常路径带着
  // 失败 Result 返回，由工作线程统一收尾（含写流水）。
  if (file_transfer) {
    file_transfer->Cancel();
  }
  transfer->cv.notify_all();
  return true;
}

std::vector<TransferSnapshot> TransferManager::ListActive() const {
  std::vector<TransferSnapshot> result;
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& entry : transfers_) {
    std::lock_guard<std::mutex> entry_lock(entry.second->mutex);
    if (!entry.second->finished) {
      result.push_back(entry.second->SnapshotLocked());
    }
  }
  return result;
}

bool TransferManager::Get(const std::string& id, TransferSnapshot* out) const {
  std::shared_ptr<Transfer> transfer;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = transfers_.find(id);
    if (it == transfers_.end()) {
      return false;
    }
    transfer = it->second;
  }
  std::lock_guard<std::mutex> lock(transfer->mutex);
  *out = transfer->SnapshotLocked();
  return true;
}

}  // namespace daemon_rt
