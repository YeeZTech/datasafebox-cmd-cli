#include "daemon/event_dispatcher.h"

#include <chrono>

namespace daemon_rt {

void EventSubscriber::Push(const dvagent::v1::Event& ev) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (stopped_) {
    return;
  }
  // Best-effort: drop the oldest event under sustained backpressure so a slow
  // client can never stall the kernel-event receive thread.
  if (queue_.size() >= kMaxQueued) {
    queue_.pop();
  }
  queue_.push(ev);
  cv_.notify_one();
}

bool EventSubscriber::WaitPop(dvagent::v1::Event* out, int timeout_ms) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                    [this]() { return stopped_ || !queue_.empty(); })) {
    return false;  // timeout: let the caller re-check stream cancellation
  }
  if (stopped_ && queue_.empty()) {
    return false;
  }
  *out = queue_.front();
  queue_.pop();
  return true;
}

void EventSubscriber::Stop() {
  std::lock_guard<std::mutex> lock(mutex_);
  stopped_ = true;
  cv_.notify_all();
}

dvagent::v1::Event ToProtoEvent(const TrammelEvent& ev) {
  dvagent::v1::Event out;
  out.set_type(static_cast<dvagent::v1::Event_Type>(ev.type));
  out.set_pid(ev.pid);
  out.set_tgid(ev.tgid);
  out.set_domain_id(ev.domain_id);
  out.set_is_read(ev.is_read);
  out.set_timestamp(ev.timestamp);
  out.set_exec_path(ev.exec_path);
  out.set_file_path(ev.file_path);
  return out;
}

void EventDispatcher::OnKernelEvent(const TrammelEvent& ev) {
  // (3) update instance runtime state.
  if (monitor_ != nullptr && ev.domain_id > 0) {
    monitor_->TouchByDomain(ev.domain_id, ev.timestamp);
  }

  // (2) hand to CoreLib (message centre / server report).
  if (notify_sink_) {
    notify_sink_(ev);
  }

  // (1) fan out to active dv streams matching the domain filter.
  const dvagent::v1::Event proto = ToProtoEvent(ev);
  std::lock_guard<std::mutex> lock(subs_mutex_);
  for (const auto& sub : subscribers_) {
    if (sub->domain_filter() == 0 || sub->domain_filter() == ev.domain_id) {
      sub->Push(proto);
    }
  }
}

std::shared_ptr<EventSubscriber> EventDispatcher::AddSubscriber(int domain_filter) {
  auto sub = std::make_shared<EventSubscriber>(domain_filter);
  std::lock_guard<std::mutex> lock(subs_mutex_);
  subscribers_.push_back(sub);
  return sub;
}

void EventDispatcher::RemoveSubscriber(const std::shared_ptr<EventSubscriber>& sub) {
  if (sub) {
    sub->Stop();
  }
  std::lock_guard<std::mutex> lock(subs_mutex_);
  for (auto it = subscribers_.begin(); it != subscribers_.end(); ++it) {
    if (*it == sub) {
      subscribers_.erase(it);
      return;
    }
  }
}

void EventDispatcher::DataChangeSubscriber::Push(const dvagent::v1::DataChangeEvent& ev) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (stopped_) {
    return;
  }
  if (queue_.size() >= kMaxQueued) {
    queue_.pop();
  }
  queue_.push(ev);
  cv_.notify_one();
}

bool EventDispatcher::DataChangeSubscriber::WaitPop(dvagent::v1::DataChangeEvent* out,
                                                    int timeout_ms) {
  std::unique_lock<std::mutex> lock(mutex_);
  if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                    [this]() { return stopped_ || !queue_.empty(); })) {
    return false;
  }
  if (stopped_ && queue_.empty()) {
    return false;
  }
  *out = queue_.front();
  queue_.pop();
  return true;
}

void EventDispatcher::DataChangeSubscriber::Stop() {
  std::lock_guard<std::mutex> lock(mutex_);
  stopped_ = true;
  cv_.notify_all();
}

void EventDispatcher::OnDataChange(const dvagent::v1::DataChangeEvent& ev) {
  std::lock_guard<std::mutex> lock(data_change_subs_mutex_);
  for (const auto& sub : data_change_subscribers_) {
    sub->Push(ev);
  }
}

std::shared_ptr<EventDispatcher::DataChangeSubscriber> EventDispatcher::AddDataChangeSubscriber() {
  auto sub = std::make_shared<DataChangeSubscriber>();
  std::lock_guard<std::mutex> lock(data_change_subs_mutex_);
  data_change_subscribers_.push_back(sub);
  return sub;
}

void EventDispatcher::RemoveDataChangeSubscriber(const std::shared_ptr<DataChangeSubscriber>& sub) {
  if (sub) {
    sub->Stop();
  }
  std::lock_guard<std::mutex> lock(data_change_subs_mutex_);
  for (auto it = data_change_subscribers_.begin(); it != data_change_subscribers_.end(); ++it) {
    if (*it == sub) {
      data_change_subscribers_.erase(it);
      return;
    }
  }
}

}  // namespace daemon_rt
