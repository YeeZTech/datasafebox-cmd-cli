#include "web/job_registry.h"

#include <QDateTime>
#include <thread>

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
};

JobRegistry& JobRegistry::Instance() {
  static JobRegistry registry;
  return registry;
}

std::string JobRegistry::Start(Work work) {
  auto job = std::make_shared<Job>();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    job->id = "JOB_" + std::to_string(QDateTime::currentSecsSinceEpoch()) + "_" +
              std::to_string(next_id_++);
    jobs_[job->id] = job;
  }

  // detach：作业的生命周期由 shared_ptr 维持，不绑在任何一条 HTTP 连接上，
  // 浏览器断开也不会中断已在进行的写入。
  std::thread([job, work = std::move(work)]() {
    const bridge::OpResult result = work([job](quint64 processed, quint64 total) {
      std::lock_guard<std::mutex> lock(job->mutex);
      job->processed = processed;
      job->total = total;
    });
    std::lock_guard<std::mutex> lock(job->mutex);
    job->ok = result.ok;
    job->code = result.code;
    job->message = result.error;
    job->finished = true;
  }).detach();

  return job->id;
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
  return true;
}

}  // namespace web
