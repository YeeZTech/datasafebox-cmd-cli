#include "daemon/fs_browser.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <utility>

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bridge/app_paths.h"

namespace daemon_rt {
namespace fs_browser {
namespace {

QString ToQ(const std::string& value) { return QString::fromStdString(value); }
std::string ToStd(const QString& value) { return value.toStdString(); }

// 路径 p 是否落在 prefix 之内（含 prefix 自身）。按分段比较，避免 "/rootfs" 被
// "/root" 前缀匹配命中。
bool IsUnder(const std::string& path, const std::string& prefix) {
  if (prefix.empty() || prefix == "/") {
    return false;
  }
  if (path == prefix) {
    return true;
  }
  return path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0 &&
         path[prefix.size()] == '/';
}

// 后缀匹配，不区分大小写（.SEALED 也应命中 .sealed 过滤）。
bool MatchesSuffix(const std::string& name, const std::string& suffix) {
  if (suffix.empty()) {
    return true;
  }
  return ToQ(name).endsWith(ToQ(suffix), Qt::CaseInsensitive);
}

std::string DefaultStartPath() {
  const QString home = QDir::homePath();
  if (!home.isEmpty() && QFileInfo(home).isDir()) {
    return ToStd(home);
  }
  return "/";
}

// /proc/self/mountinfo 里所有已挂载的设备源，用于判定块设备是否被占用。
// 复用 mountinfo 而不是 mount(8)：无需外部进程，且给的是内核视角的真值。
std::vector<std::pair<std::string, std::string>> ReadMountedSources() {
  std::vector<std::pair<std::string, std::string>> mounts;  // (source, mount_point)
  std::ifstream mountinfo("/proc/self/mountinfo");
  if (!mountinfo.is_open()) {
    return mounts;
  }
  std::string line;
  while (std::getline(mountinfo, line)) {
    // 格式: id parent major:minor root mount_point options... - fstype source super_options
    std::istringstream iss(line);
    std::vector<std::string> fields;
    std::string field;
    while (iss >> field) {
      fields.push_back(field);
    }
    const auto separator = std::find(fields.begin(), fields.end(), "-");
    if (separator == fields.end() || fields.size() < 5) {
      continue;
    }
    const size_t source_index = static_cast<size_t>(separator - fields.begin()) + 2;
    if (source_index < fields.size()) {
      mounts.emplace_back(fields[source_index], fields[4]);
    }
  }
  return mounts;
}

// lsblk 一次给全 fstype/label/mountpoint/model，比逐个 sysfs 文件拼可靠得多。
// 不可用时（精简系统/容器）回退到纯 sysfs，功能降级但不报错。
bool RunLsblk(QJsonDocument* out) {
  QProcess process;
  process.start(QStringLiteral("lsblk"),
                {QStringLiteral("-J"), QStringLiteral("-b"), QStringLiteral("-o"),
                 QStringLiteral("NAME,PATH,SIZE,FSTYPE,LABEL,MOUNTPOINT,RM,MODEL,TYPE")});
  if (!process.waitForStarted(3000) || !process.waitForFinished(5000)) {
    process.kill();
    return false;
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    return false;
  }
  QJsonParseError error{};
  *out = QJsonDocument::fromJson(process.readAllStandardOutput(), &error);
  return error.error == QJsonParseError::NoError && out->isObject();
}

// 承载根文件系统的那块设备一定不能拿去做实例盘（会被格式化）。
std::string RootBackingSource() {
  for (const auto& mount : ReadMountedSources()) {
    if (mount.second == "/") {
      return mount.first;
    }
  }
  return std::string();
}

void EvaluateEligibility(BlockDevice* device, const std::string& type,
                         const std::string& root_source) {
  // 判定口径与 `dv instance create --disk` 的要求一致：必须是未挂载、未被占用的分区。
  if (type != "part") {
    device->eligible = false;
    device->ineligible_reason = "不是磁盘分区";
    return;
  }
  if (!device->mount_point.empty()) {
    device->eligible = false;
    device->ineligible_reason = "已挂载于 " + device->mount_point;
    return;
  }
  if (!root_source.empty() && device->path == root_source) {
    device->eligible = false;
    device->ineligible_reason = "承载根文件系统";
    return;
  }
  if (device->fs_type == "crypto_LUKS") {
    // 已是 LUKS 盘：可能正被别的实例使用，创建流程会重新格式化，先拦住。
    device->eligible = false;
    device->ineligible_reason = "已是 LUKS 加密盘，可能被其它实例占用";
    return;
  }
  if (device->size_bytes == 0) {
    device->eligible = false;
    device->ineligible_reason = "容量为 0";
    return;
  }
  device->eligible = true;
}

void CollectFromLsblkNode(const QJsonObject& node, const std::string& root_source,
                          std::vector<BlockDevice>* out, const std::string& parent_model) {
  BlockDevice device;
  device.name = ToStd(node.value(QStringLiteral("name")).toString());
  device.path = ToStd(node.value(QStringLiteral("path")).toString());
  if (device.path.empty() && !device.name.empty()) {
    device.path = "/dev/" + device.name;
  }
  const QJsonValue size = node.value(QStringLiteral("size"));
  device.size_bytes =
      size.isString() ? size.toString().toULongLong() : static_cast<uint64_t>(size.toDouble());
  device.fs_type = ToStd(node.value(QStringLiteral("fstype")).toString());
  device.label = ToStd(node.value(QStringLiteral("label")).toString());
  device.mount_point = ToStd(node.value(QStringLiteral("mountpoint")).toString());
  const QJsonValue removable = node.value(QStringLiteral("rm"));
  device.removable =
      removable.isString() ? removable.toString() == QStringLiteral("1") : removable.toBool();
  device.model = ToStd(node.value(QStringLiteral("model")).toString());
  if (device.model.empty()) {
    device.model = parent_model;
  }
  const std::string type = ToStd(node.value(QStringLiteral("type")).toString());

  EvaluateEligibility(&device, type, root_source);
  if (type == "part" || type == "disk") {
    out->push_back(device);
  }

  for (const QJsonValue& child : node.value(QStringLiteral("children")).toArray()) {
    if (child.isObject()) {
      CollectFromLsblkNode(child.toObject(), root_source, out, device.model);
    }
  }
}

std::string ReadSysfsLine(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return std::string();
  }
  return ToStd(QString::fromUtf8(file.readLine()).trimmed());
}

// lsblk 不可用时的降级路径：只从 sysfs 拿名字/容量/可移动位，拿不到 fstype/label。
std::vector<BlockDevice> ListBlockDevicesFromSysfs() {
  std::vector<BlockDevice> devices;
  const std::string root_source = RootBackingSource();
  const auto mounts = ReadMountedSources();

  QDir sys_block(QStringLiteral("/sys/block"));
  for (const QString& disk : sys_block.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
    const QString disk_dir = sys_block.filePath(disk);
    const std::string model = ReadSysfsLine(disk_dir + QStringLiteral("/device/model"));
    QDir disk_entry(disk_dir);
    for (const QString& part :
         disk_entry.entryList(QStringList() << disk + QStringLiteral("*"), QDir::Dirs)) {
      BlockDevice device;
      device.name = ToStd(part);
      device.path = "/dev/" + device.name;
      device.model = model;
      // sysfs 的 size 单位是 512 字节扇区。
      device.size_bytes =
          ToQ(ReadSysfsLine(disk_entry.filePath(part) + QStringLiteral("/size"))).toULongLong() *
          512ULL;
      device.removable = ReadSysfsLine(disk_dir + QStringLiteral("/removable")) == "1";
      for (const auto& mount : mounts) {
        if (mount.first == device.path) {
          device.mount_point = mount.second;
          break;
        }
      }
      EvaluateEligibility(&device, "part", root_source);
      devices.push_back(device);
    }
  }
  return devices;
}

}  // namespace

std::string CanonicalizePath(const std::string& raw) {
  const QString absolute = QDir::cleanPath(QDir::current().absoluteFilePath(ToQ(raw)));
  std::string head = ToStd(absolute);
  std::string tail;
  char buf[PATH_MAX];
  while (true) {
    if (::realpath(head.c_str(), buf) != nullptr) {
      std::string canonical(buf);
      if (!tail.empty()) {
        if (canonical == "/") {
          canonical.clear();
        }
        canonical += tail;
      }
      return canonical;
    }
    const size_t slash = head.find_last_of('/');
    if (slash == std::string::npos || head == "/") {
      return ToStd(absolute);
    }
    tail = "/" + head.substr(slash + 1) + tail;
    head = slash == 0 ? "/" : head.substr(0, slash);
  }
}

bool IsDeniedPath(const std::string& canonical_path) {
  static const char* const kSystemDenylist[] = {"/proc", "/sys", "/dev", "/run"};
  for (const char* prefix : kSystemDenylist) {
    if (IsUnder(canonical_path, prefix)) {
      return true;
    }
  }
  // 守护进程自己的数据根：session.json（活 token）与 domain.db（加密业务库）都在里面。
  // BaseDir 是 DataRoot 的上一级，两者都要挡——DataRoot 在 BaseDir 之下，但 BaseDir
  // 直接持有 config.ini，同样不该被浏览。
  for (const QString& own : {app_paths::BaseDir(), app_paths::DataRoot()}) {
    if (own.isEmpty()) {
      continue;
    }
    if (IsUnder(canonical_path, CanonicalizePath(ToStd(own)))) {
      return true;
    }
  }
  return false;
}

bool ListDirectory(const std::string& path, const ListOptions& options, DirListing* out,
                   int* error_code, std::string* error) {
  const std::string target = path.empty() ? DefaultStartPath() : CanonicalizePath(path);

  struct stat target_stat {};
  if (::stat(target.c_str(), &target_stat) != 0) {
    *error_code = 5;
    *error = "路径不存在: " + target;
    return false;
  }
  if (!S_ISDIR(target_stat.st_mode)) {
    *error_code = 2;
    *error = "不是目录: " + target;
    return false;
  }
  if (IsDeniedPath(target)) {
    // 明确报错而不是回空列表：静默的空目录会让用户以为"这里确实没东西"，
    // 反复去点，而不是明白这块区域不开放。
    *error_code = 4;
    *error = "该目录不允许浏览: " + target;
    return false;
  }

  out->path = target;
  out->parent = target == "/" ? std::string() : ToStd(QFileInfo(ToQ(target)).absolutePath());
  out->entries.clear();
  out->truncated = false;

  QDir dir(ToQ(target));
  QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System;
  if (options.show_hidden) {
    filters |= QDir::Hidden;
  }
  // 目录在前、同类按名称排序：与用户在文件管理器里的预期一致。
  const QFileInfoList infos =
      dir.entryInfoList(filters, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);

  for (const QFileInfo& info : infos) {
    // 用 lstat 判定软链本身，再用 QFileInfo::isDir()（跟随软链）判定"点进去是不是目录"。
    struct stat link_stat {};
    const std::string entry_path = ToStd(info.absoluteFilePath());
    const bool is_symlink =
        ::lstat(entry_path.c_str(), &link_stat) == 0 && S_ISLNK(link_stat.st_mode);
    const bool is_dir = info.isDir();

    if (options.dirs_only && !is_dir) {
      continue;
    }
    if (!is_dir && !MatchesSuffix(ToStd(info.fileName()), options.name_filter)) {
      continue;
    }

    // 解析后的路径才是调用方随后会拿去 encrypt/import 的东西，因此拒绝清单要按它判。
    const std::string resolved = CanonicalizePath(entry_path);
    if (IsDeniedPath(resolved)) {
      continue;
    }

    // 过滤在计数之前：上限不该被无关文件消耗掉。
    if (out->entries.size() >= kMaxEntries) {
      out->truncated = true;
      break;
    }

    DirEntry entry;
    entry.name = ToStd(info.fileName());
    entry.path = resolved;
    entry.is_dir = is_dir;
    entry.is_symlink = is_symlink;
    entry.size = is_dir ? 0 : static_cast<uint64_t>(info.size());
    entry.modified_at = static_cast<uint64_t>(info.lastModified().toSecsSinceEpoch());
    // root 下 access() 基本恒真，但坏软链会失败——据此把它们置灰，避免用户选中
    // 一个提交时才报错的条目。
    entry.readable = ::access(resolved.c_str(), R_OK) == 0;
    out->entries.push_back(std::move(entry));
  }
  return true;
}

std::vector<BlockDevice> ListBlockDevices() {
  QJsonDocument document;
  if (!RunLsblk(&document)) {
    return ListBlockDevicesFromSysfs();
  }
  std::vector<BlockDevice> devices;
  const std::string root_source = RootBackingSource();
  for (const QJsonValue& node : document.object().value(QStringLiteral("blockdevices")).toArray()) {
    if (node.isObject()) {
      CollectFromLsblkNode(node.toObject(), root_source, &devices, std::string());
    }
  }
  return devices;
}

}  // namespace fs_browser
}  // namespace daemon_rt
