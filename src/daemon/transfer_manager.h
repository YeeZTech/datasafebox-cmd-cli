#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_TRANSFER_MANAGER_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_TRANSFER_MANAGER_H_

#include <QString>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dscc {
namespace transfer {
class FileTransfer;
}  // namespace transfer
}  // namespace dscc

// 后台文件传输的所有者。
//
// 关键点：传输的生命周期属于**这个管理器**，不属于任何一次 RPC。
//   StartTransfer 立即返回 transfer_id 后就把传输交给一条后台线程；
//   WatchTransfer 只是挂上去看，可以反复挂载/断开——网关重启、浏览器关掉标签页，
//   传输照跑。取件码有效期 1 小时，对方随时可能来取，"没人在看"绝不是中止的理由。
//   中止只有一条路：显式 Cancel。
//
// 这替代了阶段一那版把传输绑在一次 gRPC 流上的廉价实现。
namespace daemon_rt {

// 与 dscc::kTransferStatus*（dscc/core/interface/user_assets.h）取值一致。
constexpr int kTransferDirectionSend = 1;
constexpr int kTransferDirectionRecv = 2;
constexpr int kTransferStatusRunning = 0;
constexpr int kTransferStatusOk = 1;
constexpr int kTransferStatusFailed = 2;
constexpr int kTransferStatusCanceled = 3;

// 一条待写入的发送端流水。字段与 dscc::TransferRecordInfo 对应，但这里刻意
// 不引 CoreLib 的头：TransferManager 跑在传输工作线程上，而 CoreLib 是线程亲和的，
// 直接调用会绕过守护进程的 op_mutex_ + BridgeExecutor 串行化。写入改由守护进程
// 装上的 RecordSink 完成——它知道怎么安全地进 CoreLib。
struct TransferRecordUpdate {
  QString transfer_id;
  int direction = kTransferDirectionSend;
  QString file_path;
  QString file_name;
  uint64_t size = 0;
  uint64_t bytes = 0;
  QString room_code;
  QString domain_code;
  int64_t started_at = 0;
  int64_t finished_at = 0;  // 0 = 未结束
  int status = 0;           // 0 进行中，1 成功，2 失败，3 已取消
  QString error;
};

struct TransferSnapshot {
  std::string id;
  int direction = kTransferDirectionSend;
  // 发送任务：待发文件。接收任务：收完之前为空，收完后是实际落盘的绝对路径
  // （同名文件会被追加 " (1)" 后缀，故必须由传输结果回填，不能拼出来）。
  QString file_path;
  QString file_name;
  QString room_code;
  QString domain_code;
  QString output_dir;  // 仅接收任务：落盘目录
  int stage = 0;       // 同 dvagent.v1.TransferProgress.Stage
  uint64_t processed = 0;
  uint64_t total = 0;
  bool finished = false;
  bool ok = false;
  bool canceled = false;
  QString error;
  int64_t started_at = 0;   // epoch 秒
  int64_t finished_at = 0;  // epoch 秒
  // 状态版本号。观察者据此判断"自上次看到之后有没有变化"，从而支持中途挂载。
  uint64_t version = 0;
};

class TransferManager {
 public:
  static TransferManager& Instance();

  // 流水写入口。守护进程启动时装一次；未装时不记流水（传输照常进行）。
  // 会在 gRPC 线程（开始）与传输工作线程（收尾）上被调用，实现必须自己负责
  // 串行化与线程切换。
  using RecordSink = std::function<void(const TransferRecordUpdate&)>;
  void SetRecordSink(RecordSink sink);

  // 启动一次发送。成功返回非空 transfer_id；失败填 *error 并返回空串。
  // 流水归属不再需要 user_id：记录落在当前用户自己的 domain.db 里。
  std::string Start(const QString& file_path, const QString& domain_code,
                    const QString& signaling_url, bool tls_insecure, QString* error);

  // 启动一次取件。语义与 Start 完全一致（后台跑、可反复挂载观察、只有 Cancel 能
  // 中止），只是方向相反：room_code 是调用方给的，file_path 由传输结果回填。
  // 与发送共用 kMaxConcurrent——两者都占着一个信令房间和一条 WebRTC 连接。
  std::string StartReceive(const QString& room_code, const QString& output_dir,
                           const QString& signaling_url, bool tls_insecure, QString* error);

  // 挂载观察。on_update 每次状态变化时被调用（含挂载瞬间的当前状态）；返回 false
  // 即停止观察——**只是停止观察，不会中止传输**。传输结束后返回。
  // id 不存在返回 false。
  bool Watch(const std::string& id, const std::function<bool(const TransferSnapshot&)>& on_update);

  // 请求取消。id 不存在返回 false。
  bool Cancel(const std::string& id);

  // 当前仍在进行中的传输（不含已结束的）。
  std::vector<TransferSnapshot> ListActive() const;

  // 单次快照；id 不存在返回 false。
  bool Get(const std::string& id, TransferSnapshot* out) const;

  // 同时进行的发送上限。守护进程同时服务 dv 与 dvwebd，每个房间独占一个最长
  // 600s 的等待窗口，不设限会在信令服务侧攒下大量空房间。
  static constexpr int kMaxConcurrent = 4;
  // 已结束的传输在内存里保留多久（供收尾后仍挂着的观察者读到终态）。
  // 永久流水在 CoreLib 的 domain.db 里，这里只是短期缓存。
  static constexpr int64_t kRetainFinishedSeconds = 10 * 60;

 private:
  struct Transfer;

  TransferManager() = default;

  // 调用方须持有 mutex_。
  void EvictLocked();

  // Start / StartReceive 共用的登记：分配 id、查并发上限、落表。
  // 返回空 shared_ptr 表示已达上限（*error 已填）。调用方须**不**持有 mutex_。
  std::shared_ptr<Transfer> Admit(int direction, QString* error);

  // Start / StartReceive 共用的起跑：装回调、拉起工作线程、收尾写流水。
  // 按 transfer->direction 决定调 SendFile 还是 ReceiveFile——除了这一处分叉，
  // 两个方向的状态机、观察者唤醒与流水写入完全一致。
  void Launch(const std::shared_ptr<Transfer>& transfer, const QString& signaling_url,
              bool tls_insecure);

  // 把一条流水交给已装上的 sink；未装时静默丢弃。
  void EmitRecord(const TransferRecordUpdate& update) const;

  mutable std::mutex mutex_;
  std::map<std::string, std::shared_ptr<Transfer>> transfers_;
  uint64_t next_id_ = 1;
  // 独立于 mutex_：收尾写流水时不该还攥着传输表的锁。
  mutable std::mutex sink_mutex_;
  RecordSink record_sink_;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_TRANSFER_MANAGER_H_
