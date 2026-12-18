#include "daemon/instance_monitor.h"

namespace daemon_rt {

void InstanceMonitor::Register(const std::string& instance_code, int domain_id,
                               const std::string& mount_point) {
  std::lock_guard<std::mutex> lock(mutex_);
  Status& s = by_code_[instance_code];
  // If the instance was previously registered to a different domain, drop the
  // stale reverse mapping first.
  if (s.domain_id != 0 && s.domain_id != domain_id) {
    domain_to_code_.erase(s.domain_id);
  }
  s.instance_code = instance_code;
  s.domain_id = domain_id;
  s.mount_point = mount_point;
  s.state = State::kRunning;
  if (domain_id > 0) {
    domain_to_code_[domain_id] = instance_code;
  }
}

void InstanceMonitor::Unregister(const std::string& instance_code) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = by_code_.find(instance_code);
  if (it == by_code_.end()) {
    return;
  }
  if (it->second.domain_id > 0) {
    domain_to_code_.erase(it->second.domain_id);
  }
  by_code_.erase(it);
}

std::string InstanceMonitor::TouchByDomain(int domain_id, uint64_t ts) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = domain_to_code_.find(domain_id);
  if (it == domain_to_code_.end()) {
    return std::string();
  }
  auto sit = by_code_.find(it->second);
  if (sit != by_code_.end()) {
    sit->second.last_event_ts = ts;
  }
  return it->second;
}

std::optional<InstanceMonitor::Status> InstanceMonitor::Get(
    const std::string& instance_code) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = by_code_.find(instance_code);
  if (it == by_code_.end()) {
    return std::nullopt;
  }
  return it->second;
}

std::vector<std::string> InstanceMonitor::ActiveMountPoints() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<std::string> mounts;
  mounts.reserve(by_code_.size());
  for (const auto& entry : by_code_) {
    if (!entry.second.mount_point.empty()) {
      mounts.push_back(entry.second.mount_point);
    }
  }
  return mounts;
}

}  // namespace daemon_rt
