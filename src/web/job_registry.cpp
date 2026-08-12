#include "web/job_registry.h"

#include <QDateTime>
#include <algorithm>
#include <thread>
#include <utility>
#include <vector>

#include <openssl/rand.h>

namespace web {
namespace {

// 不可预测的作业 id。
//
// 旧实现是 "JOB_<epoch 秒>_<自增>"，任何人都能推算出别人的 id；而 Get()/Cancel()
// 只按 id 查表、不校验归属，等于把"看别人作业的进度/结果路径"和"取消别人的传输"
// 都开放了出去。改成 128 bit 随机后，id 本身就是那道归属凭证。
std::string NewJobId() {
  unsigned char raw[16] = {0};
  if (RAND_bytes(raw, sizeof(raw)) != 1) {
    return std::string();
  }
  static const char kHex[] = "0123456789abcdef";
  std::string id = "JOB_";
  id.reserve(4 + sizeof(raw) * 2);
  for (unsigned char byte : raw) {
    id.push_back(kHex[byte >> 4]);
    id.push_back(kHex[byte & 0x0F]);
  }
  return id;
}

}  // namespace

struct JobRegistry::Job {
  std::string id;
  mutable std::mutex mutex;
  uint64_t processed = 0;
  uint64_t total = 0;
  bool finished = false;
  bool ok = false;
  int code = 0;
  QString message;
  JobStage stage = JobStage::kCreatingRoom;
  QString room_code;
  QString file_name;
  QString result_path;
  bool cancel_requested = false;
  // 完成时刻（epoch 秒），0 表示未完成。淘汰只看已完成的作业。
  int64_t finished_at = 0;
};

void JobRegistry::Handle::SetProgress(uint64_t processed, uint64_t total) const {
  std::lock_guard<std::mutex> lock(job_->mutex);
  job_->processed = processed;
  job_->total = total;
}

void JobRegistry::Handle::SetStage(JobStage stage) const {
  std::lock_guard<std::mutex> lock(job_->mutex);
  job_->stage = stage;
}

void JobRegistry::Handle::SetRoomCode(const QString& room_code) const {
  std::lock_guard<std::mutex> lock(job_->mutex);
  job_->room_code = room_code;
}

void JobRegistry::Handle::SetFileName(const QString& file_name) const {
  std::lock_guard<std::mutex> lock(job_->mutex);
  job_->file_name = file_name;
}

void JobRegistry::Handle::SetResultPath(const QString& result_path) const {
  std::lock_guard<std::mutex> lock(job_->mutex);
  job_->result_path = result_path;
}

bool JobRegistry::Handle::CancelRequested() const {
  std::lock_guard<std::mutex> lock(job_->mutex);
  return job_->cancel_requested;
}

QString JobStageText(JobStage stage) {
  switch (stage) {
    case JobStage::kCreatingRoom:
      return QStringLiteral("申请取件码中");
    case JobStage::kWaitingPeer:
      return QStringLiteral("等待对方取件");
    case JobStage::kConnecting:
      return QStringLiteral("正在建立连接");
    case JobStage::kTransferring:
      return QStringLiteral("传输中");
    case JobStage::kFinished:
      return QStringLiteral("已结束");
  }
  return QString();
}

QString TransferStatusText(int status) {
  switch (status) {
    case 0:
      return QStringLiteral("传输中");
    case 1:
      return QStringLiteral("传输完成");
    case 2:
      return QStringLiteral("传输失败");
    case 3:
      return QStringLiteral("已取消");
    default:
      return QStringLiteral("未知");
  }
}

JobRegistry& JobRegistry::Instance() {
  static JobRegistry registry;
  return registry;
}

void JobRegistry::EvictLocked() {
  const int64_t now = QDateTime::currentSecsSinceEpoch();
  for (auto it = jobs_.begin(); it != jobs_.end();) {
    bool drop = false;
    {
      std::lock_guard<std::mutex> lock(it->second->mutex);
      drop = it->second->finished && it->second->finished_at != 0 &&
             now - it->second->finished_at > kRetainFinishedSeconds;
    }
    it = drop ? jobs_.erase(it) : std::next(it);
  }
  if (jobs_.size() <= kMaxJobs) {
    return;
  }
  // 仍然超量：按完成时刻从早到晚淘汰。未完成的作业永不淘汰——它们还在写文件。
  std::vector<std::pair<int64_t, std::string>> finished;
  for (const auto& entry : jobs_) {
    std::lock_guard<std::mutex> lock(entry.second->mutex);
    if (entry.second->finished) {
      finished.emplace_back(entry.second->finished_at, entry.first);
    }
  }
  std::sort(finished.begin(), finished.end());
  for (const auto& entry : finished) {
    if (jobs_.size() <= kMaxJobs) {
      break;
    }
    jobs_.erase(entry.second);
  }
}

std::string JobRegistry::StartRich(RichWork work) {
  auto job = std::make_shared<Job>();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    EvictLocked();
    // 未完成作业的并发上限。EvictLocked 只淘汰已完成的作业（未完成的还在写文件，
    // 不能丢），所以没有这道闸的话，反复调用创建接口就能无限堆积 detached 线程。
    size_t running = 0;
    for (const auto& entry : jobs_) {
      std::lock_guard<std::mutex> job_lock(entry.second->mutex);
      if (!entry.second->finished) {
        ++running;
      }
    }
    if (running >= kMaxRunningJobs) {
      return std::string();
    }
    job->id = NewJobId();
    if (job->id.empty()) {
      return std::string();
    }
    jobs_[job->id] = job;
  }

  // detach：作业的生命周期由 shared_ptr 维持，不绑在任何一条 HTTP 连接上，
  // 浏览器断开也不会中断已在进行的写入/传输。
  std::thread([job, work = std::move(work)]() {
    const bridge::OpResult result = work(Handle(job));
    std::lock_guard<std::mutex> lock(job->mutex);
    job->ok = result.ok;
    job->code = result.code;
    job->message = result.error;
    job->stage = JobStage::kFinished;
    job->finished = true;
    job->finished_at = QDateTime::currentSecsSinceEpoch();
  }).detach();

  return job->id;
}

std::string JobRegistry::Start(Work work) {
  // 老形态的适配层：加密/导入/导出只上报字节进度，不涉及阶段与取消。
  return StartRich([work = std::move(work)](const Handle& handle) {
    return work(
        [&handle](quint64 processed, quint64 total) { handle.SetProgress(processed, total); });
  });
}

bool JobRegistry::Get(const std::string& id, JobSnapshot* out) const {
  std::shared_ptr<Job> job;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = jobs_.find(id);
    if (it == jobs_.end()) {
      return false;
    }
    job = it->second;
  }
  std::lock_guard<std::mutex> lock(job->mutex);
  out->id = job->id;
  out->processed = job->processed;
  out->total = job->total;
  out->finished = job->finished;
  out->ok = job->ok;
  out->code = job->code;
  out->message = job->message;
  out->stage = job->stage;
  out->room_code = job->room_code;
  out->file_name = job->file_name;
  out->result_path = job->result_path;
  return true;
}

bool JobRegistry::Cancel(const std::string& id) {
  std::shared_ptr<Job> job;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = jobs_.find(id);
    if (it == jobs_.end()) {
      return false;
    }
    job = it->second;
  }
  std::lock_guard<std::mutex> lock(job->mutex);
  job->cancel_requested = true;
  return true;
}

}  // namespace web
