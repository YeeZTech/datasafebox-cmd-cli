#ifndef DATASAFEBOX_CMD_CLI_TEST_FAKE_SYSTEM_OPS_H_
#define DATASAFEBOX_CMD_CLI_TEST_FAKE_SYSTEM_OPS_H_

#include <functional>
#include <string>

#include "kernel/trammel_client.h"
#include "storage/disk_provisioner.h"

// Test fake covering both system seams (disk provisioning and the trammel kernel device).
// Members left unset fall back to the real implementation, matching the semantics of the
// per-flow hook structs this replaces: a scenario only intercepts the operations it assigns.
struct FakeSystemOps : storage::DiskProvisioner, kernel::TrammelClient {
  std::function<bool(const std::string&, storage::CreateDiskTarget&, std::string&)>
      resolve_create_disk_target;
  std::function<bool(const std::string&, storage::DiskPartitionTarget&, std::string&)>
      resolve_format_target;
  std::function<bool(const std::string&, const std::string&, const std::string&,
                     storage::InstanceMountState&, std::string&)>
      mount_instance_device;
  std::function<bool(const std::string&, std::string&)> unmount_mount_point;
  std::function<bool(const std::string&, std::string&)> format_device_ext4;
  std::function<bool(const std::string&, std::string&)> close_luks_mapping;
  std::function<bool(const std::string&, int&, std::string&)> add_trammel_domain;
  std::function<bool(int, std::string&)> remove_trammel_domain;
  std::function<bool(const std::string&, const std::string&, std::string&)> add_file_whitelist;
  std::function<bool(int, const std::string&, const std::string&, std::string&)> add_proc_whitelist;
  std::function<kernel::RemoveProcWhitelistResult(int, const std::string&, const std::string&)>
      remove_proc_whitelist;
  std::function<bool(std::string&)> unpin_trammel;

  // storage::DiskProvisioner
  bool ResolveCreateDiskTarget(const std::string& disk, storage::CreateDiskTarget& target,
                               std::string& error) override {
    if (resolve_create_disk_target) {
      return resolve_create_disk_target(disk, target, error);
    }
    return system_disk_.ResolveCreateDiskTarget(disk, target, error);
  }
  bool ResolveStandalonePartitionTarget(const std::string& instance_disk_path,
                                        storage::DiskPartitionTarget& target,
                                        std::string& error) override {
    if (resolve_format_target) {
      return resolve_format_target(instance_disk_path, target, error);
    }
    return system_disk_.ResolveStandalonePartitionTarget(instance_disk_path, target, error);
  }
  bool MountInstanceDevice(const std::string& instance_disk_path, const std::string& instance_code,
                           const std::string& domain_private_key_hex,
                           storage::InstanceMountState& state, std::string& error) override {
    if (mount_instance_device) {
      return mount_instance_device(instance_disk_path, instance_code, domain_private_key_hex, state,
                                   error);
    }
    return system_disk_.MountInstanceDevice(instance_disk_path, instance_code,
                                            domain_private_key_hex, state, error);
  }
  bool UnmountMountPoint(const std::string& mount_point, std::string& error) override {
    if (unmount_mount_point) {
      return unmount_mount_point(mount_point, error);
    }
    return system_disk_.UnmountMountPoint(mount_point, error);
  }
  bool FormatDeviceExt4(const std::string& device_path, std::string& error) override {
    if (format_device_ext4) {
      return format_device_ext4(device_path, error);
    }
    return system_disk_.FormatDeviceExt4(device_path, error);
  }
  bool CloseLuksMapping(const std::string& mapper_name, std::string& error) override {
    if (close_luks_mapping) {
      return close_luks_mapping(mapper_name, error);
    }
    return system_disk_.CloseLuksMapping(mapper_name, error);
  }

  // kernel::TrammelClient
  bool AddDomain(const std::string& path, int& domain_id, std::string& error) override {
    if (add_trammel_domain) {
      return add_trammel_domain(path, domain_id, error);
    }
    return device_trammel_.AddDomain(path, domain_id, error);
  }
  bool RemoveDomain(int domain_id, std::string& error) override {
    if (remove_trammel_domain) {
      return remove_trammel_domain(domain_id, error);
    }
    return device_trammel_.RemoveDomain(domain_id, error);
  }
  bool AddFileWhitelist(const std::string& path, const std::string& hash_hex,
                        std::string& error) override {
    if (add_file_whitelist) {
      return add_file_whitelist(path, hash_hex, error);
    }
    return device_trammel_.AddFileWhitelist(path, hash_hex, error);
  }
  bool AddProcWhitelist(int domain_id, const std::string& path, const std::string& hash_hex,
                        std::string& error) override {
    if (add_proc_whitelist) {
      return add_proc_whitelist(domain_id, path, hash_hex, error);
    }
    return device_trammel_.AddProcWhitelist(domain_id, path, hash_hex, error);
  }
  kernel::RemoveProcWhitelistResult RemoveProcWhitelist(int domain_id, const std::string& path,
                                                        const std::string& hash_hex) override {
    if (remove_proc_whitelist) {
      return remove_proc_whitelist(domain_id, path, hash_hex);
    }
    return device_trammel_.RemoveProcWhitelist(domain_id, path, hash_hex);
  }
  bool Unpin(std::string& error) override {
    if (unpin_trammel) {
      return unpin_trammel(error);
    }
    return device_trammel_.Unpin(error);
  }

 private:
  storage::SystemDiskProvisioner system_disk_;
  kernel::TrammelDeviceClient device_trammel_;
};

struct ScopedSystemOpsOverride {
  explicit ScopedSystemOpsOverride(FakeSystemOps& ops) {
    storage::SetDiskProvisionerForTest(&ops);
    kernel::SetTrammelClientForTest(&ops);
  }
  ~ScopedSystemOpsOverride() {
    storage::SetDiskProvisionerForTest(nullptr);
    kernel::SetTrammelClientForTest(nullptr);
  }
  ScopedSystemOpsOverride(const ScopedSystemOpsOverride&) = delete;
  ScopedSystemOpsOverride& operator=(const ScopedSystemOpsOverride&) = delete;
};

#endif  // DATASAFEBOX_CMD_CLI_TEST_FAKE_SYSTEM_OPS_H_
