#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_INSTANCE_LOCALITY_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_INSTANCE_LOCALITY_H_

// 实例的数据卷此刻在不在这台机器上。
//
// 实例是账号级的逻辑对象，挂载却是本机对某个物理卷的绑定——同一账号在第二台
// 机器登录时，同步下来的实例记录既没有 disk_partition 也没有 volumn_id
// （InstanceChangesUpdater 从不合并这两列）。判据必须是"这个卷在不在本机"，
// 而不是"本机是不是当初创建它的机器"：加密盘是可携带的，插到哪台机器，实例
// 就应该在哪台可用。
//
// 卷 id 优先于设备路径：路径会随重启和插口变化漂移，卷 id 跟着盘走。

#include <string>

#include "dscc/core/interface/user_assets.h"
#include "dscc/core/storage/disk_utils.h"
#include "dscc/core/storage/instance_paths.h"

namespace daemon_convert {

// 与 proto InstanceInfo.locality 及 bridge::kInstanceLocality* 保持一致。
enum InstanceLocality {
  kLocalityAvailable = 0,        // 卷在本机，可以挂载
  kLocalityDeviceMissing = 1,    // 本机记录了这块盘，但设备当前不在（盘拔了）
  kLocalityNotOnThisMachine = 2  // 本机从无此卷的绑定记录（从其他设备同步而来）
};

// resolved_device 可为空指针；仅在返回 kLocalityAvailable 时被写入。
inline int ProbeInstanceLocality(const std::string& disk_partition, const std::string& volume_id,
                                 std::string* resolved_device = nullptr) {
  // 卷 id 优先：盘换了机器或换了插口，这一条依然成立。
  std::string device;
  if (dscc::storage::ResolveDeviceByVolumeId(volume_id, device)) {
    if (resolved_device != nullptr) {
      *resolved_device = device;
    }
    return kLocalityAvailable;
  }

  if (dscc::storage::Trim(disk_partition).empty()) {
    return kLocalityNotOnThisMachine;
  }

  if (!dscc::storage::ResolveRealPath(disk_partition, device) ||
      !dscc::storage::IsBlockDevice(device)) {
    return kLocalityDeviceMissing;
  }

  if (resolved_device != nullptr) {
    *resolved_device = device;
  }
  return kLocalityAvailable;
}

// `mounted` 由调用方传入已经查好的结果。判定挂载要整表扫一遍 /proc/self/mounts
// （ResolveInstancePath -> GetMountInfoForResolvedPath），而下发实例前 Fill() 为了
// 填 mounted 字段必然已经查过一次——让它把答案带进来，别在这里再扫一遍。
inline int ProbeInstanceLocality(const dscc::InstanceInfo& info, bool mounted) {
  if (info.storage_mode == dscc::InstanceStorageMode::kDirectory) {
    // Core only exposes this local path after validating its persisted binding.
    // Do not infer ownership from path existence or an external mount.
    if (info.directory_path.isEmpty()) return kLocalityNotOnThisMachine;
    return info.directory_available ? kLocalityAvailable : kLocalityDeviceMissing;
  }
  if (info.storage_mode != dscc::InstanceStorageMode::kEncryptedDevice)
    return kLocalityDeviceMissing;
  // 已经挂着，就是这台机器上最硬的证据——盘必然在本机，无论路径还写着什么、
  // 卷 id 是不是空的。放在最前面，免得路径漂移之类的探测失败把一个正在用的实例
  // 判成"不可用"，反过来锁死启动/加白名单/删除。
  if (mounted) {
    return kLocalityAvailable;
  }
  return ProbeInstanceLocality(info.disk_partition.toStdString(), info.volumn_id.toStdString());
}

// Releasing a known directory binding does not require its backing mount.
inline bool CanReleaseUnavailableDirectory(const dscc::InstanceInfo& info) {
  return info.storage_mode == dscc::InstanceStorageMode::kDirectory &&
         !info.directory_path.isEmpty() && info.disk_partition.isEmpty() &&
         info.volumn_id.isEmpty();
}

// No missing/unknown discriminator can authorize owned-mount cleanup.
inline std::string OwnedMountPointForCleanup(const dscc::InstanceInfo& info) {
  if (info.storage_mode != dscc::InstanceStorageMode::kEncryptedDevice ||
      !info.directory_path.isEmpty() || info.instance_code.isEmpty())
    return {};
  return dscc::storage::MountPointForInstance(info.instance_code.toStdString());
}

// 调用方手上没有现成的挂载状态时用这个（自己查一次挂载表）。
inline int ProbeInstanceLocality(const dscc::InstanceInfo& info) {
  if (info.storage_mode != dscc::InstanceStorageMode::kEncryptedDevice)
    return ProbeInstanceLocality(info, false);
  const std::string code = info.instance_code.toStdString();
  return ProbeInstanceLocality(
      info, dscc::storage::ResolveInstancePath(dscc::storage::MountPointForInstance(code)).mounted);
}

}  // namespace daemon_convert

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_INSTANCE_LOCALITY_H_
