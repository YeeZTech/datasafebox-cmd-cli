#ifndef DATASAFEBOX_CMD_CLI_SRC_STORAGE_DISK_PROVISIONER_H_
#define DATASAFEBOX_CMD_CLI_SRC_STORAGE_DISK_PROVISIONER_H_

#include <string>

namespace storage {

// Resolved block device for `instance create --disk`.
struct CreateDiskTarget {
  std::string device_path;
  std::string volume_id;
  long long volume_size_bytes = 0;
};

// Resolved mount/device info for an instance disk path (used by the delete/format flow).
struct DiskPartitionTarget {
  std::string resolved_path;
  std::string mount_point;
  std::string mount_source;
  std::string device_path;
};

// What MountInstanceDevice actually performed, so failure paths only roll back state they own.
struct InstanceMountState {
  std::string mount_point;
  std::string mapper_name;
  bool mounted_here = false;
  bool opened_here = false;
  bool luks_formatted = false;
};

// Disk preparation, LUKS mapping, and mount operations for instance volumes. Tests install a fake
// via SetDiskProvisionerForTest so command flows can run without real block devices.
class DiskProvisioner {
 public:
  virtual ~DiskProvisioner() = default;

  virtual bool ResolveCreateDiskTarget(const std::string& disk, CreateDiskTarget& target,
                                       std::string& error) = 0;
  virtual bool ResolveStandalonePartitionTarget(const std::string& instance_disk_path,
                                                DiskPartitionTarget& target,
                                                std::string& error) = 0;
  virtual bool MountInstanceDevice(const std::string& instance_disk_path,
                                   const std::string& instance_code,
                                   const std::string& domain_private_key_hex,
                                   InstanceMountState& state, std::string& error) = 0;
  virtual bool UnmountMountPoint(const std::string& mount_point, std::string& error) = 0;
  virtual bool FormatDeviceExt4(const std::string& device_path, std::string& error) = 0;
  virtual bool CloseLuksMapping(const std::string& mapper_name, std::string& error) = 0;
};

// Default implementation backed by the real system: stat/mount tables, libcryptsetup, mkfs.ext4.
class SystemDiskProvisioner : public DiskProvisioner {
 public:
  bool ResolveCreateDiskTarget(const std::string& disk, CreateDiskTarget& target,
                               std::string& error) override;
  bool ResolveStandalonePartitionTarget(const std::string& instance_disk_path,
                                        DiskPartitionTarget& target, std::string& error) override;
  bool MountInstanceDevice(const std::string& instance_disk_path, const std::string& instance_code,
                           const std::string& domain_private_key_hex, InstanceMountState& state,
                           std::string& error) override;
  bool UnmountMountPoint(const std::string& mount_point, std::string& error) override;
  bool FormatDeviceExt4(const std::string& device_path, std::string& error) override;
  bool CloseLuksMapping(const std::string& mapper_name, std::string& error) override;
};

// Process-wide provisioner used by command flows; returns the system implementation unless a test
// override is installed. Replaced by explicit injection once commands take their dependencies
// directly.
DiskProvisioner& GetDiskProvisioner();

// Installs a test override; pass nullptr to restore the system implementation.
void SetDiskProvisionerForTest(DiskProvisioner* provisioner);

}  // namespace storage

#endif  // DATASAFEBOX_CMD_CLI_SRC_STORAGE_DISK_PROVISIONER_H_
