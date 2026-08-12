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
                 QStringLiteral("NAME,PATH,SIZE,FSTYPE,LABEL,MOUNTPOINT,RM,MODEL,TYPE,MAJ:MIN")});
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

// 一个节点自身之下（分区表 / LVM / dm-crypt 映射等）是否已经"长出"了别的设备，
// 以及那些子设备里有没有已挂载的——用来判定"选中并格式化这块设备"会不会连带
// 破坏或抹掉别处正在用的数据。递归到底：sda3 (LVM2_member) 的挂载点在它的子设备
// ubuntu--vg-ubuntu--lv 上而不是 sda3 自己，不往下看会误判成"未挂载、可用"。
struct DescendantInfo {
  bool has_partition_child = false;  // 直接子设备里有分区表条目（disk 下挂着 part）
  bool has_any_child = false;        // 直接或间接挂着任何子设备（part/lvm/crypt 等）
  std::string mount_point;           // 子孙中第一个非空挂载点，空表示都没挂载
};

DescendantInfo InspectDescendants(const QJsonObject& node) {
  DescendantInfo info;
  for (const QJsonValue& child_value : node.value(QStringLiteral("children")).toArray()) {
    if (!child_value.isObject()) {
      continue;
    }
    info.has_any_child = true;
    const QJsonObject child = child_value.toObject();
    if (ToStd(child.value(QStringLiteral("type")).toString()) == "part") {
      info.has_partition_child = true;
    }
    const std::string child_mount = ToStd(child.value(QStringLiteral("mountpoint")).toString());
    if (info.mount_point.empty() && !child_mount.empty()) {
      info.mount_point = child_mount;
    }
    const DescendantInfo nested = InspectDescendants(child);
    info.has_partition_child = info.has_partition_child || nested.has_partition_child;
    if (info.mount_point.empty()) {
      info.mount_point = nested.mount_point;
    }
  }
  return info;
}

void EvaluateEligibility(BlockDevice* device, const std::string& type,
                         const std::string& root_source, const DescendantInfo& descendants,
                         int major_number, const std::string& occupied_by_instance) {
  // 判定口径：未挂载、未被占用即可，不再要求必须是分区——没有分区表、可以直接
  // 使用的整盘（如 sdb/sdc）与分区同等对待；但盘下若已经长出分区表/LVM/加密映射
  // 等子设备，说明格式化这一块会连带破坏子设备上的数据，仍然要拦住。
  if (type != "part" && type != "disk") {
    device->eligible = false;
    device->ineligible_reason = "不是磁盘或分区";
    return;
  }
  if (major_number == 2) {
    // LANANA 保留 major 2 给软驱：type 同样报 "disk"，放开整盘限制后会被误判成
    // 一块空盘（无子设备、未挂载、有大小），必须单独拦掉。
    device->eligible = false;
    device->ineligible_reason = "软驱设备，不支持用作实例盘";
    return;
  }
  if (!occupied_by_instance.empty()) {
    // 必须先于挂载检查：已授权但还没 start 过的实例，加密盘要到 start 才初始化，
    // 这时候既不挂载也没有分区表/LVM 子设备，lsblk 看着就是一块空盘。
    device->eligible = false;
    device->ineligible_reason = "已分配给安全域实例 " + occupied_by_instance;
    return;
  }
  if (!device->mount_point.empty()) {
    device->eligible = false;
    device->ineligible_reason = "已挂载于 " + device->mount_point;
    return;
  }
  if (descendants.has_partition_child) {
    // 整盘下已有分区表：原因落在"含有分区"本身，不点名具体哪个分区挂载了什么，
    // 否则像 sda 这种盘会被报成"已挂载于 /boot"，让人误以为整块盘只被 /boot 占用。
    device->eligible = false;
    device->ineligible_reason = "磁盘包含分区，请选择具体分区";
    return;
  }
  if (!descendants.mount_point.empty()) {
    // 自己没挂载，但下面的子设备（LVM 逻辑卷、已解锁的 LUKS 映射等）挂载着。
    device->eligible = false;
    device->ineligible_reason = "已挂载于 " + descendants.mount_point;
    return;
  }
  if (descendants.has_any_child) {
    device->eligible = false;
    device->ineligible_reason = "已被其它卷层占用（LVM/加密映射）";
    return;
  }
  if (!root_source.empty() && device->path == root_source) {
    device->eligible = false;
    device->ineligible_reason = "承载根文件系统";
    return;
  }
  if (device->fs_type == "crypto_LUKS") {
    // 已是 LUKS 盘且当前没有解锁映射：可能只是暂时关闭，仍可能被其它实例占用。
    device->eligible = false;
    device->ineligible_reason = "已是 LUKS 加密盘，可能被其它实例占用";
    return;
  }
  if (device->size_bytes == 0) {
    device->eligible = false;
    device->ineligible_reason = "容量为 0";
    return;
  }
  // LUKS2 头部占用 16 MiB，分区容量必须大于此值才能正常初始化。
  constexpr uint64_t kMinSizeForLuks = 16ULL * 1024 * 1024;  // 16 MiB
  if (device->size_bytes <= kMinSizeForLuks) {
    device->eligible = false;
    device->ineligible_reason = "容量不足 16 MB，无法用作 LUKS 加密盘";
    return;
  }
  // 只允许使用 ext4 文件系统的分区或空白分区（无文件系统）。
  // 空白分区会在实例启动时被格式化为 LUKS 加密盘。
  // 其他文件系统类型（如已有数据的 ntfs、xfs 等）不允许使用，避免数据丢失。
  if (!device->fs_type.empty() && device->fs_type != "ext4") {
    device->eligible = false;
    device->ineligible_reason =
        "文件系统类型 " + device->fs_type + " 不支持，仅支持 ext4 或空白分区";
    return;
  }
  device->eligible = true;
}

void CollectFromLsblkNode(const QJsonObject& node, const std::string& root_source,
                          const std::map<std::string, std::string>& occupied_by,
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
  // "maj:min" 形如 "2:0"；只取主设备号，用来识别软驱（major 2，LANANA 固定分配）。
  const QString maj_min = node.value(QStringLiteral("maj:min")).toString();
  const int major_number = maj_min.section(QLatin1Char(':'), 0, 0).toInt();

  const auto occupied_it = occupied_by.find(device.path);
  EvaluateEligibility(&device, type, root_source, InspectDescendants(node), major_number,
                      occupied_it != occupied_by.end() ? occupied_it->second : std::string());
  if (type == "part" || type == "disk") {
    out->push_back(device);
  }

  for (const QJsonValue& child : node.value(QStringLiteral("children")).toArray()) {
    if (child.isObject()) {
      CollectFromLsblkNode(child.toObject(), root_source, occupied_by, out, device.model);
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
std::vector<BlockDevice> ListBlockDevicesFromSysfs(
    const std::map<std::string, std::string>& occupied_by) {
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
      // 降级路径没有 lsblk 的树形结构（拿不到子设备/挂载/主设备号），只能按
      // "无子设备、非软驱" 处理——这里枚举的都是分区子目录，本就不会遇到软驱。
      const auto occupied_it = occupied_by.find(device.path);
      EvaluateEligibility(&device, "part", root_source, DescendantInfo{}, /*major_number=*/0,
                          occupied_it != occupied_by.end() ? occupied_it->second : std::string());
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

// 路径中是否有任意一段命中名字。用于拦截"深度不固定"的凭据目录：
// /root/.ssh、/home/alice/.ssh、/home/alice/projects/.aws 都要挡，
// 靠前缀列表是穷举不完的。
bool HasDeniedSegment(const std::string& canonical_path) {
  // 这些目录里躺的是私钥、云凭据与 kubeconfig。它们对"选文件加密/导入"这个
  // 用途毫无价值，却是拿到之后可以直接横向移动的东西，没有理由列给使用者看。
  static const char* const kDeniedSegments[] = {".ssh",  ".gnupg",  ".aws",
                                                ".kube", ".docker", ".password-store"};

  size_t begin = 0;
  while (begin < canonical_path.size()) {
    size_t end = canonical_path.find('/', begin);
    if (end == std::string::npos) {
      end = canonical_path.size();
    }
    const std::string segment = canonical_path.substr(begin, end - begin);
    for (const char* denied : kDeniedSegments) {
      if (segment == denied) {
        return true;
      }
    }
    begin = end + 1;
  }
  return false;
}

bool IsDeniedPath(const std::string& canonical_path) {
  // /proc /sys /dev /run: 伪文件系统与设备节点，浏览它们没有意义且容易触发阻塞读。
  // /etc /boot /var/lib /var/log: 系统凭据（shadow、各类服务的密钥）、引导链与
  //   服务状态目录。守护进程是 root，不设限的话 Web 端登录用户等于拿到一个
  //   任意读的入口；这些位置同样不是用户会去挑业务文件的地方。
  //
  // 注意这里仍是黑名单：其余位置照常可浏览，"选择文件加密/导入"的现有流程不受
  // 影响。收紧的只是那些取到就能直接扩大权限的目标。
  static const char* const kSystemDenylist[] = {"/proc", "/sys",  "/dev",     "/run",
                                                "/etc",  "/boot", "/var/lib", "/var/log"};
  for (const char* prefix : kSystemDenylist) {
    if (IsUnder(canonical_path, prefix)) {
      return true;
    }
  }
  if (HasDeniedSegment(canonical_path)) {
    return true;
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

std::vector<BlockDevice> ListBlockDevices(const std::map<std::string, std::string>& occupied_by) {
  QJsonDocument document;
  if (!RunLsblk(&document)) {
    return ListBlockDevicesFromSysfs(occupied_by);
  }
  std::vector<BlockDevice> devices;
  const std::string root_source = RootBackingSource();
  for (const QJsonValue& node : document.object().value(QStringLiteral("blockdevices")).toArray()) {
    if (node.isObject()) {
      CollectFromLsblkNode(node.toObject(), root_source, occupied_by, &devices, std::string());
    }
  }
  return devices;
}

}  // namespace fs_browser
}  // namespace daemon_rt
