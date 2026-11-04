#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_FS_BROWSER_INTERNAL_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_FS_BROWSER_INTERNAL_H_

#include "daemon/fs_browser.h"

namespace daemon_rt {
namespace fs_browser {
namespace internal {
// Private inputs: synthetic contracts share the production process/decoder/policy.
struct DiskProbe {
  std::string lsblk_program = "lsblk";
  std::string mountinfo_path = "/proc/self/mountinfo";
  std::string sys_class_block = "/sys/class/block";
  std::string device_root = "/dev";
  int start_timeout_ms = 3000;
  int finish_timeout_ms = 5000;
  int kill_timeout_ms = 200;
};
std::vector<BlockDevice> ListBlockDevicesWithProbe(
    const DiskProbe& probe, const std::map<std::string, std::string>& occupied_by,
    std::string* error);
}  // namespace internal
}  // namespace fs_browser
}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_FS_BROWSER_INTERNAL_H_
