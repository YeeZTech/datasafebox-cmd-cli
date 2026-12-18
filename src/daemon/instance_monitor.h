#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_INSTANCE_MONITOR_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_INSTANCE_MONITOR_H_

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace daemon_rt {

// Resident runtime state of started instances. Maps kernel domain_id <->
// instance_code so kernel events (which carry domain_id) can be attributed to
// an instance, and answers dv's status queries / StreamInstanceStatus.
class InstanceMonitor {
 public:
  enum class State { kStopped = 0, kRunning = 1 };

  struct Status {
    std::string instance_code;
    int domain_id = 0;
    std::string mount_point;
    State state = State::kStopped;
    uint64_t last_event_ts = 0;
  };

  // Registers a started instance (domain_id assigned by the kernel).
  void Register(const std::string& instance_code, int domain_id, const std::string& mount_point);
  void Unregister(const std::string& instance_code);

  // Bumps the last-event timestamp for the instance owning this domain.
  // Returns the instance_code, or empty if the domain is not tracked.
  std::string TouchByDomain(int domain_id, uint64_t ts);

  std::optional<Status> Get(const std::string& instance_code) const;
  std::vector<std::string> ActiveMountPoints() const;

 private:
  mutable std::mutex mutex_;
  std::map<std::string, Status> by_code_;
  std::map<int, std::string> domain_to_code_;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_INSTANCE_MONITOR_H_
