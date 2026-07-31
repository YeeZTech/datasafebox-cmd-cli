#include "web/job_registry.h"

#include <QDateTime>
#include <algorithm>
#include <thread>
#include <utility>
#include <vector>

namespace web {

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
    job->id = "JOB_" + std::to_string(QDateTime::currentSecsSinceEpoch()) + "_" +
              std::to_string(next_id_++);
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
