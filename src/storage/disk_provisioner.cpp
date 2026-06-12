#include "storage/disk_provisioner.h"

#include <cerrno>
#include <cstring>
#include <vector>

#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "storage/luks_volume.h"
#include "utils/utils.h"

namespace storage {
namespace {

DiskProvisioner* test_override = nullptr;

bool IsBlockDevicePath(const std::string& path, std::string& error) {
  error.clear();
  if (path.empty()) {
    error = "设备路径为空";
    return false;
  }

  struct stat st {};
  if (stat(path.c_str(), &st) != 0) {
    error = "访问设备路径失败: " + path + ": " + std::string(std::strerror(errno));
    return false;
  }
  if (!S_ISBLK(st.st_mode)) {
    error = "设备路径不是块设备: " + path;
    return false;
  }
  return true;
}

struct CommandCaptureResult {
  bool ok = false;
  int exit_code = -1;
  std::string output;
  std::string error;
};

CommandCaptureResult RunCommandCaptureOutput(const std::vector<std::string>& argv) {
  CommandCaptureResult result;
  if (argv.empty() || argv.front().empty()) {
    result.error = "命令路径为空";
    return result;
  }
  if (!utils::FileExists(argv.front())) {
    result.error = "未找到命令: " + argv.front();
    return result;
  }

  int pipefd[2] = {-1, -1};
  if (pipe(pipefd) != 0) {
    result.error = "创建管道失败: " + std::string(std::strerror(errno));
    return result;
  }

  pid_t pid = fork();
  if (pid < 0) {
    const int saved_errno = errno;
    close(pipefd[0]);
    close(pipefd[1]);
    result.error = "创建子进程失败: " + std::string(std::strerror(saved_errno));
    return result;
  }

  if (pid == 0) {
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[0]);
    close(pipefd[1]);

    std::vector<char*> exec_argv;
    exec_argv.reserve(argv.size() + 1);
    for (const auto& arg : argv) {
      exec_argv.push_back(const_cast<char*>(arg.c_str()));
    }
    exec_argv.push_back(nullptr);

    execv(argv.front().c_str(), exec_argv.data());
    _exit(127);
  }

  close(pipefd[1]);
  char buffer[4096];
  while (true) {
    const ssize_t count = read(pipefd[0], buffer, sizeof(buffer));
    if (count > 0) {
      result.output.append(buffer, static_cast<size_t>(count));
      continue;
    }
    if (count == 0) {
      break;
    }
    if (errno == EINTR) {
      continue;
    }

    const int saved_errno = errno;
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    result.error = "读取命令输出失败: " + std::string(std::strerror(saved_errno));
    return result;
  }
  close(pipefd[0]);

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      result.error = "等待命令结束失败: " + std::string(std::strerror(errno));
      return result;
    }
  }

  if (!WIFEXITED(status)) {
    result.error = "命令异常退出";
    return result;
  }

  result.ok = true;
  result.exit_code = WEXITSTATUS(status);
  return result;
}

bool FormatDeviceExt4Impl(const std::string& device_path, std::string& error) {
  error.clear();
  if (device_path.empty()) {
    error = "设备路径为空";
    return false;
  }

  const auto result = RunCommandCaptureOutput({"/usr/sbin/mkfs.ext4", "-F", "--", device_path});
  if (!result.ok) {
    error = result.error;
    return false;
  }
  if (result.exit_code != 0) {
    error = "调用 /usr/sbin/mkfs.ext4 失败(exitCode=" + std::to_string(result.exit_code) + ")";
    const std::string output_summary = utils::Trim(result.output);
    if (!output_summary.empty()) {
      error += ": " + output_summary;
    }
    return false;
  }
  return true;
}

}  // namespace

bool SystemDiskProvisioner::ResolveCreateDiskTarget(const std::string& disk,
                                                    CreateDiskTarget& target, std::string& error) {
  error.clear();
  target = {};

  if (disk.empty()) {
    error = "设备路径为空";
    return false;
  }
  if (!utils::ResolveRealPath(disk, target.device_path)) {
    error = "无法解析设备路径: " + disk;
    return false;
  }
  if (!IsBlockDevicePath(target.device_path, error)) {
    return false;
  }

  std::string mount_point;
  if (utils::FindMountPointForDevice(target.device_path, mount_point)) {
    error = "设备已挂载，请先卸载。设备: " + target.device_path + "，挂载点: " + mount_point;
    return false;
  }
  if (utils::DeviceHasHolders(target.device_path)) {
    error = "设备已被其他设备映射占用（可能已被 LUKS 打开），请先关闭。设备: " + target.device_path;
    return false;
  }

  if (!utils::GetBlockDeviceVolumeInfo(target.device_path, target.volume_id,
                                       target.volume_size_bytes)) {
    error = "无法读取设备容量信息: " + target.device_path;
    return false;
  }
  // volume_id 允许为空：空白盘会在首次启动时初始化为 LUKS 加密盘并补记 UUID。
  return true;
}

bool SystemDiskProvisioner::ResolveStandalonePartitionTarget(const std::string& instance_disk_path,
                                                             DiskPartitionTarget& target,
                                                             std::string& error) {
  error.clear();
  target = {};

  if (instance_disk_path.empty()) {
    error = "实例磁盘路径为空";
    return false;
  }

  // New records store the partition block-device path; the device may or may not be mounted.
  std::string resolved_device;
  if (utils::ResolveRealPath(instance_disk_path, resolved_device) &&
      utils::IsBlockDevice(resolved_device)) {
    target.resolved_path = resolved_device;
    target.mount_source = resolved_device;
    target.device_path = resolved_device;
    (void)utils::FindMountPointForDevice(resolved_device, target.mount_point);
    return true;
  }

  // Legacy records store the mount point of the partition.
  if (!utils::ResolveMountInfoForPath(instance_disk_path, target.resolved_path, target.mount_point,
                                      target.mount_source)) {
    error = "解析实例磁盘路径挂载信息失败: " + instance_disk_path;
    return false;
  }
  if (target.resolved_path != target.mount_point) {
    error = "实例路径不是独立磁盘分区挂载点。实例路径: " + instance_disk_path +
            "，实际挂载点: " + target.mount_point;
    return false;
  }
  if (!utils::BuildDevicePathFromMountSource(target.mount_source, target.device_path)) {
    error = "挂载源不是块设备: " + target.mount_source;
    return false;
  }
  if (!IsBlockDevicePath(target.device_path, error)) {
    return false;
  }
  return true;
}

// Unlock and mount the instance partition for start. The instance record must store a
// block-device path: the device is a LUKS container keyed by the domain private key — blank
// devices are initialized (luksFormat + inner ext4) on first start — then opened as
// /dev/mapper/dv-<instance_code> and mounted at /mnt/<instance_code>. Plain (non-LUKS)
// filesystem paths are rejected: instance data is only allowed on an encrypted volume, and any
// failure to set up the LUKS container aborts the start. mounted_here/opened_here report what
// this call performed, so failure paths only roll back state they own.
bool SystemDiskProvisioner::MountInstanceDevice(const std::string& instance_disk_path,
                                                const std::string& instance_code,
                                                const std::string& domain_private_key_hex,
                                                InstanceMountState& state, std::string& error) {
  error.clear();
  state = {};

  std::string resolved_device;
  if (!utils::ResolveRealPath(instance_disk_path, resolved_device) ||
      !utils::IsBlockDevice(resolved_device)) {
    error = "实例磁盘路径不是块设备: " + instance_disk_path +
            "。实例数据必须存放在 LUKS 加密盘上，不允许使用未加密的普通文件系统路径";
    return false;
  }

  if (instance_code.empty()) {
    error = "实例编号为空，无法确定挂载点";
    return false;
  }

  const std::string mapper_name = LuksMapperNameForInstance(instance_code);
  const std::string mapper_path = LuksMapperPathForInstance(instance_code);
  const std::string target = "/mnt/" + instance_code;

  if (utils::FileExists(mapper_path)) {
    // Mapping left over from a previous run; reuse it.
    state.mapper_name = mapper_name;
  } else {
    std::string existing_mount;
    if (utils::FindMountPointForDevice(resolved_device, existing_mount)) {
      error = "设备已挂载于其他位置，请先卸载。设备: " + resolved_device +
              "，挂载点: " + existing_mount;
      return false;
    }
    if (utils::DeviceHasHolders(resolved_device)) {
      error = "设备已被其他设备映射占用（可能已被 LUKS 打开），请先关闭。设备: " + resolved_device;
      return false;
    }
    if (domain_private_key_hex.empty()) {
      error = "缺少安全域私钥，无法解锁加密盘";
      return false;
    }

    if (!IsLuksDevice(resolved_device)) {
      std::string luks_error;
      if (!LuksFormatDevice(resolved_device, domain_private_key_hex, luks_error)) {
        error = "初始化 LUKS 加密盘失败: " + luks_error;
        return false;
      }
      state.luks_formatted = true;
    }

    std::string open_error;
    if (!LuksOpenDevice(resolved_device, mapper_name, domain_private_key_hex, open_error)) {
      error = "解锁 LUKS 加密盘失败（安全域私钥不匹配或设备异常）: " + open_error;
      return false;
    }
    state.mapper_name = mapper_name;
    state.opened_here = true;

    if (state.luks_formatted) {
      std::string mkfs_error;
      if (!FormatDeviceExt4Impl(mapper_path, mkfs_error)) {
        std::string close_error;
        LuksCloseMapping(mapper_name, close_error);
        state.opened_here = false;
        error = "初始化加密盘文件系统失败: " + mkfs_error;
        return false;
      }
    }
  }

  auto fail_with_close = [&](const std::string& message) {
    if (state.opened_here) {
      std::string close_error;
      LuksCloseMapping(mapper_name, close_error);
      state.opened_here = false;
    }
    error = message;
    return false;
  };

  std::string mapper_mount;
  if (utils::FindMountPointForDevice(mapper_path, mapper_mount)) {
    if (mapper_mount == target) {
      state.mount_point = target;
      return true;
    }
    return fail_with_close("加密盘已挂载于其他位置，请先卸载。映射设备: " + mapper_path +
                           "，挂载点: " + mapper_mount);
  }

  if (mkdir(target.c_str(), 0755) != 0 && errno != EEXIST) {
    return fail_with_close("创建挂载点目录失败: " + target + ": " +
                           std::string(std::strerror(errno)));
  }
  if (mount(mapper_path.c_str(), target.c_str(), "ext4", 0, nullptr) != 0) {
    return fail_with_close("挂载加密盘失败: " + mapper_path + " -> " + target + ": " +
                           std::string(std::strerror(errno)));
  }
  state.mount_point = target;
  state.mounted_here = true;
  return true;
}

bool SystemDiskProvisioner::UnmountMountPoint(const std::string& mount_point, std::string& error) {
  error.clear();
  if (mount_point.empty()) {
    error = "挂载点为空";
    return false;
  }
  if (umount(mount_point.c_str()) != 0) {
    error = "卸载挂载点失败: " + mount_point + ": " + std::string(std::strerror(errno));
    return false;
  }
  return true;
}

bool SystemDiskProvisioner::FormatDeviceExt4(const std::string& device_path, std::string& error) {
  return FormatDeviceExt4Impl(device_path, error);
}

bool SystemDiskProvisioner::CloseLuksMapping(const std::string& mapper_name, std::string& error) {
  return storage::LuksCloseMapping(mapper_name, error);
}

DiskProvisioner& GetDiskProvisioner() {
  static SystemDiskProvisioner system_provisioner;
  return test_override != nullptr ? *test_override : system_provisioner;
}

void SetDiskProvisionerForTest(DiskProvisioner* provisioner) { test_override = provisioner; }

}  // namespace storage
