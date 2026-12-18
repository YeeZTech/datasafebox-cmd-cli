#include "daemon/fs_browser.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "bridge/app_paths.h"
#include "daemon/fs_browser_internal.h"

extern char** environ;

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

// Unknown metadata must never be interpreted as an unused/blank device.
struct MountSnapshot {
  std::map<std::string, std::string> points;  // major:minor -> decoded mountpoint
  std::string root_source;
};

bool DeviceIdentity(const QString& value) {
  static const QRegularExpression pattern(QStringLiteral("^[0-9]+:[0-9]+$"));
  if (!pattern.match(value).hasMatch()) return false;
  bool major_ok = false, minor_ok = false;
  value.section(':', 0, 0).toUInt(&major_ok);
  value.section(':', 1, 1).toUInt(&minor_ok);
  return major_ok && minor_ok &&
         QString::number(value.section(':', 0, 0).toUInt()) + ':' +
                 QString::number(value.section(':', 1, 1).toUInt()) ==
             value;
}

bool DecodeMountField(const std::string& raw, std::string* decoded) {
  decoded->clear();
  for (size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] != '\\') {
      decoded->push_back(raw[i]);
      continue;
    }
    if (i + 3 >= raw.size()) return false;
    const std::string escape = raw.substr(i + 1, 3);
    if (escape == "040")
      decoded->push_back(' ');
    else if (escape == "011")
      decoded->push_back('\t');
    else if (escape == "012")
      decoded->push_back('\n');
    else if (escape == "134")
      decoded->push_back('\\');
    else
      return false;
    i += 3;
  }
  return true;
}

bool ReadMountedSources(const std::string& path, MountSnapshot* mounts, std::string* error) {
  std::ifstream input(path);
  if (!input.is_open()) {
    *error = "mountinfo unavailable";
    return false;
  }
  std::string line;
  bool root_seen = false;
  while (std::getline(input, line)) {
    std::istringstream iss(line);
    std::vector<std::string> fields;
    for (std::string field; iss >> field;) fields.push_back(field);
    const auto separator = std::find(fields.begin(), fields.end(), "-");
    const size_t index = static_cast<size_t>(separator - fields.begin());
    if (separator == fields.end() || index < 6 || index + 4 != fields.size() ||
        !DeviceIdentity(ToQ(fields[2]))) {
      *error = "mountinfo malformed";
      return false;
    }
    std::string point, source, root;
    if (!DecodeMountField(fields[4], &point) || point.empty() || point[0] != '/' ||
        !DecodeMountField(fields[3], &root) || root.empty() || root[0] != '/' ||
        !DecodeMountField(fields[index + 2], &source)) {
      *error = "mountinfo invalid path";
      return false;
    }
    mounts->points.emplace(fields[2], point);
    if (point == "/") {
      root_seen = true;
      mounts->root_source = source;
    }
  }
  if (input.bad() || !root_seen) {
    *error = input.bad() ? "mountinfo read failed" : "mountinfo missing root mount";
    return false;
  }
  return true;
}

// A SIGKILL cannot complete while a child is in uninterruptible kernel I/O.
// Retain ownership outside the serialized bridge, with at most one pending
// child. Further discovery fails closed until that child has been reaped.
class LsblkChildSupervisor {
 public:
  LsblkChildSupervisor() : worker_([this] { Reap(); }) {}
  ~LsblkChildSupervisor() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    changed_.notify_one();
    worker_.join();
  }
  bool Pending() {
    std::lock_guard<std::mutex> lock(mutex_);
    return child_ != 0;
  }
  void Adopt(pid_t child) {
    std::lock_guard<std::mutex> lock(mutex_);
    child_ = child;
    changed_.notify_one();
  }
  std::mutex operation;

 private:
  void Reap() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      if (child_ != 0) {
        int status = 0;
        const pid_t result = ::waitpid(child_, &status, WNOHANG);
        if (result == child_ || (result < 0 && errno == ECHILD)) {
          child_ = 0;
          std::cerr << "[fs_browser] lsblk delayed cleanup complete\n";
        }
      }
      if (stopping_) {
        if (child_ != 0) {
          // Process teardown must not wait for device I/O. The kernel retains
          // the pending kill and reparents this child when the daemon exits.
          ::kill(child_, SIGKILL);
          std::cerr << "[fs_browser] lsblk cleanup pending at process exit\n";
        }
        return;
      }
      if (child_ == 0)
        changed_.wait(lock);
      else
        changed_.wait_for(lock, std::chrono::milliseconds(20));
    }
  }
  std::mutex mutex_;
  std::condition_variable changed_;
  pid_t child_ = 0;
  bool stopping_ = false;
  std::thread worker_;
};

std::string BoundedStderr(const QByteArray& data) {
  QString text = QString::fromLocal8Bit(data.left(240));
  text.replace(QRegularExpression(QStringLiteral("[\\x00-\\x1f\\x7f]")), QStringLiteral(" "));
  return ToStd(text);
}

bool RunLsblk(const internal::DiskProbe& probe, QJsonDocument* out, std::string* error) {
  static LsblkChildSupervisor supervisor;
  std::lock_guard<std::mutex> operation(supervisor.operation);
  if (supervisor.Pending()) {
    *error = "lsblk previous timeout cleanup pending; discovery not started";
    return false;
  }
  const QByteArray program =
      QFile::encodeName(QStandardPaths::findExecutable(ToQ(probe.lsblk_program)));
  if (program.isEmpty()) {
    *error = "lsblk start failed; executable unavailable";
    return false;
  }

  // Native pipes/waitpid avoid the unbounded QProcess destructor wait on kill.
  // The exec-status pipe closes on successful exec, preserving a start deadline.
  int pipes[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
  auto close_pipes = [&] {
    for (auto& pair : pipes)
      for (int& fd : pair) {
        if (fd >= 0) ::close(fd);
        fd = -1;
      }
  };
  for (auto& pair : pipes) {
    if (::pipe2(pair, O_CLOEXEC) != 0) {
      close_pipes();
      *error = "lsblk start failed; pipe unavailable";
      return false;
    }
    // Keep pipe descriptors away from stdio even if the daemon inherited a
    // closed standard descriptor; child dup2/close must not alias a pipe end.
    for (int& fd : pair) {
      if (fd > STDERR_FILENO) continue;
      const int replacement = ::fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
      if (replacement < 0) {
        close_pipes();
        *error = "lsblk start failed; pipe descriptor setup failed";
        return false;
      }
      ::close(fd);
      fd = replacement;
    }
    if (::fcntl(pair[0], F_SETFL, O_NONBLOCK) < 0) {
      close_pipes();
      *error = "lsblk start failed; pipe setup failed";
      return false;
    }
  }
  // EL8 util-linux 2.32 lacks PATH. KNAME is the kernel basename, not tree text.
  char* const args[] = {
      const_cast<char*>(program.constData()),
      const_cast<char*>("-J"),
      const_cast<char*>("-b"),
      const_cast<char*>("--tree"),
      const_cast<char*>("-o"),
      const_cast<char*>("NAME,KNAME,SIZE,FSTYPE,LABEL,MOUNTPOINT,RM,MODEL,TYPE,MAJ:MIN"),
      nullptr};
  const char* executable = program.constData();
  char** const environment = environ;
  const pid_t child = ::fork();
  if (child == 0) {
    // Only async-signal-safe calls between fork and exec in this threaded daemon.
    if (::dup2(pipes[0][1], STDOUT_FILENO) >= 0 && ::dup2(pipes[1][1], STDERR_FILENO) >= 0) {
      ::close(pipes[0][0]);
      ::close(pipes[0][1]);
      ::close(pipes[1][0]);
      ::close(pipes[1][1]);
      ::close(pipes[2][0]);
      ::execve(executable, args, environment);
    }
    const int exec_error = errno;
    (void)::write(pipes[2][1], &exec_error, sizeof(exec_error));
    ::_exit(127);
  }
  if (child < 0) {
    const int fork_error = errno;
    close_pipes();
    *error = "lsblk start failed; fork errno=" + std::to_string(fork_error);
    return false;
  }
  for (auto& pair : pipes) {
    ::close(pair[1]);
    pair[1] = -1;
  }
  QByteArray output, diagnostic;
  int status = 0;
  bool reaped = false, started = false, ended[2] = {false, false}, oversized = false;
  QElapsedTimer deadline;
  deadline.start();
  auto drain = [&](int index, QByteArray* bytes, int limit) {
    char buffer[4096];
    // Bound each drain too: continuous writes cannot defeat the deadline.
    for (int n = 0; !ended[index] && n < 64; ++n) {
      const ssize_t count = ::read(pipes[index][0], buffer, sizeof(buffer));
      if (count == 0) ended[index] = true;
      if (count <= 0) break;
      const int room = std::max(0, limit - bytes->size());
      if (index == 0 && count > room) oversized = true;
      bytes->append(buffer, std::min<int>(count, room));
    }
  };
  for (;;) {
    drain(0, &output, 8 * 1024 * 1024);
    drain(1, &diagnostic, 240);
    if (!started) {
      int exec_error = 0;
      const ssize_t count = ::read(pipes[2][0], &exec_error, sizeof(exec_error));
      if (count > 0) {
        *error = "lsblk start failed; exec errno=" + std::to_string(exec_error);
        break;
      }
      if (count == 0) {
        started = true;
        deadline.restart();
      } else if (errno != EAGAIN && errno != EINTR) {
        *error = "lsblk start failed; exec status unavailable";
        break;
      }
    }
    const pid_t result = ::waitpid(child, &status, WNOHANG);
    if (result == child) {
      reaped = true;
      break;
    }
    if (result < 0 && errno != EINTR) {
      reaped = errno == ECHILD;
      *error = "lsblk wait failed; errno=" + std::to_string(errno);
      break;
    }
    if (deadline.elapsed() >= (started ? probe.finish_timeout_ms : probe.start_timeout_ms)) {
      *error = started ? "lsblk timeout" : "lsblk start failed; timeout";
      break;
    }
    if (oversized) {
      *error = "lsblk output limit exceeded";
      break;
    }
    pollfd ready[] = {{ended[0] ? -1 : pipes[0][0], POLLIN, 0},
                      {ended[1] ? -1 : pipes[1][0], POLLIN, 0},
                      {started ? -1 : pipes[2][0], POLLIN, 0}};
    ::poll(ready, 3, 10);
  }
  if (!reaped) {
    ::kill(child, SIGKILL);
    QElapsedTimer grace;
    grace.start();
    while (grace.elapsed() < probe.kill_timeout_ms) {
      const pid_t result = ::waitpid(child, &status, WNOHANG);
      if (result == child || (result < 0 && errno == ECHILD)) {
        reaped = true;
        break;
      }
      ::poll(nullptr, 0, 5);
    }
    if (!reaped) supervisor.Adopt(child);
    *error += reaped ? "; cleanup=reaped" : "; cleanup=supervised";
  }
  drain(0, &output, 8 * 1024 * 1024);
  drain(1, &diagnostic, 240);
  close_pipes();
  if (oversized) *error = "lsblk output limit exceeded";
  if (!error->empty()) {
    *error += "; stderr=" + BoundedStderr(diagnostic);
    return false;
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    *error =
        "lsblk exit=" + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status)) +
        " abnormal=" + std::to_string(!WIFEXITED(status)) + "; stderr=" + BoundedStderr(diagnostic);
    return false;
  }
  QJsonParseError parse{};
  *out = QJsonDocument::fromJson(output, &parse);
  if (parse.error != QJsonParseError::NoError || !out->isObject()) {
    *error = "lsblk JSON category=" + std::to_string(parse.error) +
             " offset=" + std::to_string(parse.offset);
    return false;
  }
  return true;
}

bool ReadDirectory(const std::string& path, std::set<std::string>* entries) {
  DIR* dir = ::opendir(path.c_str());
  if (!dir) return false;
  errno = 0;
  while (const dirent* entry = ::readdir(dir)) {
    const std::string name(entry->d_name);
    if (name != "." && name != "..") entries->insert(name);
  }
  const int read_error = errno;
  const int close_error = ::closedir(dir);
  return read_error == 0 && close_error == 0;
}

bool ValidateNode(const QJsonObject& node, const internal::DiskProbe& probe, std::string* error,
                  int depth = 0) {
  if (depth > 64) {
    *error = "lsblk topology too deep";
    return false;
  }
  for (const char* key : {"name", "kname", "type", "maj:min"}) {
    if (!node.value(QLatin1String(key)).isString() ||
        node.value(QLatin1String(key)).toString().isEmpty()) {
      *error = std::string("lsblk missing/invalid ") + key;
      return false;
    }
  }
  for (const char* key : {"fstype", "mountpoint", "label", "model"}) {
    const QJsonValue value = node.value(QLatin1String(key));
    if (!value.isString() && !value.isNull()) {
      *error = std::string("lsblk missing/invalid ") + key;
      return false;
    }
  }
  const QString kname = node.value(QStringLiteral("kname")).toString();
  static const QRegularExpression kernel_name(QStringLiteral("^[A-Za-z0-9_!+.-]+$"));
  if (!kernel_name.match(kname).hasMatch() || kname == "." || kname == ".." ||
      !DeviceIdentity(node.value(QStringLiteral("maj:min")).toString())) {
    *error = "lsblk invalid kernel identity";
    return false;
  }
  const QJsonValue size = node.value(QStringLiteral("size"));
  bool size_ok = false;
  if (size.isString()) {
    static const QRegularExpression digits(QStringLiteral("^[0-9]+$"));
    size.toString().toULongLong(&size_ok);
    size_ok = size_ok && digits.match(size.toString()).hasMatch();
  } else if (size.isDouble()) {
    const double value = size.toDouble();
    size_ok = std::isfinite(value) && value >= 0 && value < std::ldexp(1.0, 64) &&
              std::floor(value) == value;
  }
  const QJsonValue rm = node.value(QStringLiteral("rm"));
  if (!size_ok || !(rm.isBool() || (rm.isDouble() && (rm.toDouble() == 0 || rm.toDouble() == 1)) ||
                    (rm.isString() && (rm.toString() == "0" || rm.toString() == "1")))) {
    *error = "lsblk invalid size/removable";
    return false;
  }
  if (node.contains(QStringLiteral("children")) &&
      !node.value(QStringLiteral("children")).isArray()) {
    *error = "lsblk invalid children";
    return false;
  }
  std::set<std::string> reported_holders, reported_parts;
  for (const QJsonValue& value : node.value(QStringLiteral("children")).toArray()) {
    if (!value.isObject() || !ValidateNode(value.toObject(), probe, error, depth + 1)) {
      if (error->empty()) *error = "lsblk invalid child node";
      return false;
    }
    const QJsonObject child = value.toObject();
    (child.value(QStringLiteral("type")).toString() == "part" ? reported_parts : reported_holders)
        .insert(ToStd(child.value(QStringLiteral("kname")).toString()));
  }
  const QString type = node.value(QStringLiteral("type")).toString();
  if (type != "disk" && type != "part") return true;
  const std::string sys = probe.sys_class_block + "/" + ToStd(kname);
  QFile dev(ToQ(sys + "/dev"));
  if (!dev.open(QIODevice::ReadOnly) ||
      QString::fromUtf8(dev.readAll()).trimmed() !=
          node.value(QStringLiteral("maj:min")).toString() ||
      dev.error() != QFile::NoError) {
    *error = "sysfs device identity unavailable/inconsistent";
    return false;
  }
  std::set<std::string> holders;
  if (!ReadDirectory(sys + "/holders", &holders) || holders != reported_holders) {
    *error = "sysfs holders unavailable/inconsistent with lsblk";
    return false;
  }
  if (type == "disk") {
    std::set<std::string> entries, partitions;
    if (!ReadDirectory(sys, &entries)) {
      *error = "sysfs partitions unavailable";
      return false;
    }
    for (const std::string& entry : entries) {
      struct stat st {};
      if (::stat((sys + "/" + entry + "/partition").c_str(), &st) == 0) {
        partitions.insert(entry);
      } else if (errno != ENOENT && errno != ENOTDIR) {
        *error = "sysfs partition metadata unavailable";
        return false;
      }
    }
    if (partitions != reported_parts) {
      *error = "sysfs partitions inconsistent with lsblk";
      return false;
    }
  }
  return true;
}

std::string NodeMount(const QJsonObject& node, const MountSnapshot& mounts) {
  const auto found = mounts.points.find(ToStd(node.value(QStringLiteral("maj:min")).toString()));
  return found != mounts.points.end() ? found->second
                                      : ToStd(node.value(QStringLiteral("mountpoint")).toString());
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

DescendantInfo InspectDescendants(const QJsonObject& node, const MountSnapshot& mounts) {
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
    const std::string child_mount = NodeMount(child, mounts);
    if (info.mount_point.empty() && !child_mount.empty()) {
      info.mount_point = child_mount;
    }
    const DescendantInfo nested = InspectDescendants(child, mounts);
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

void CollectFromLsblkNode(const QJsonObject& node, const MountSnapshot& mounts,
                          const internal::DiskProbe& probe,
                          const std::map<std::string, std::string>& occupied_by,
                          std::vector<BlockDevice>* out, const std::string& parent_model) {
  BlockDevice device;
  device.name = ToStd(node.value(QStringLiteral("name")).toString());
  device.path = CanonicalizePath(probe.device_root + "/" +
                                 ToStd(node.value(QStringLiteral("kname")).toString()));
  const QJsonValue size = node.value(QStringLiteral("size"));
  device.size_bytes =
      size.isString() ? size.toString().toULongLong() : static_cast<uint64_t>(size.toDouble());
  device.fs_type = ToStd(node.value(QStringLiteral("fstype")).toString());
  device.label = ToStd(node.value(QStringLiteral("label")).toString());
  device.mount_point = NodeMount(node, mounts);
  const QJsonValue removable = node.value(QStringLiteral("rm"));
  device.removable = removable.isString()
                         ? removable.toString() == QStringLiteral("1")
                         : (removable.isBool() ? removable.toBool() : removable.toDouble() == 1);
  device.model = ToStd(node.value(QStringLiteral("model")).toString());
  if (device.model.empty()) {
    device.model = parent_model;
  }
  const std::string type = ToStd(node.value(QStringLiteral("type")).toString());
  // "maj:min" 形如 "2:0"；只取主设备号，用来识别软驱（major 2，LANANA 固定分配）。
  const QString maj_min = node.value(QStringLiteral("maj:min")).toString();
  const int major_number = maj_min.section(QLatin1Char(':'), 0, 0).toInt();

  const auto occupied_it = occupied_by.find(device.path);
  EvaluateEligibility(&device, type, mounts.root_source, InspectDescendants(node, mounts),
                      major_number,
                      occupied_it != occupied_by.end() ? occupied_it->second : std::string());
  if (type == "part" || type == "disk") {
    out->push_back(device);
  }

  for (const QJsonValue& child : node.value(QStringLiteral("children")).toArray()) {
    if (child.isObject()) {
      CollectFromLsblkNode(child.toObject(), mounts, probe, occupied_by, out, device.model);
    }
  }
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

bool IsWriteDeniedPath(const std::string& canonical_path) {
  if (canonical_path.empty() || canonical_path == "/") {
    return true;
  }
  if (IsDeniedPath(canonical_path)) {
    return true;
  }
  static const char* const kWriteDenylist[] = {"/usr",       "/lib",  "/lib64",     "/bin",
                                               "/sbin",      "/opt",  "/var/spool", "/var/run",
                                               "/var/cache", "/snap", "/srv"};
  for (const char* prefix : kWriteDenylist) {
    if (IsUnder(canonical_path, prefix)) {
      return true;
    }
  }
  return false;
}

std::string DefaultReceiveDir() {
  const std::string home = CanonicalizePath(ToStd(QDir::homePath()));
  if (home.empty() || home == "/") {
    return std::string();
  }
  const std::string dir = home + "/dv-downloads";
  struct stat st {};
  if (::lstat(dir.c_str(), &st) == 0) {
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
      return std::string();
    }
    return dir;
  }
  if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
    return std::string();
  }
  if (::lstat(dir.c_str(), &st) != 0 || S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
    return std::string();
  }
  return dir;
}

bool IsSealedFileName(const std::string& canonical_path) {
  const QString base = QFileInfo(ToQ(canonical_path)).fileName();
  return base.size() > 7 && base.endsWith(QStringLiteral(".sealed"), Qt::CaseInsensitive);
}

bool ValidateRegularSourceFile(const std::string& raw_path, std::string* canonical_out,
                               int* error_code, std::string* error) {
  const QString trimmed = ToQ(raw_path).trimmed();
  if (trimmed.isEmpty()) {
    if (error_code) *error_code = 2;
    if (error) *error = "源文件路径不能为空";
    return false;
  }
  const std::string canonical = CanonicalizePath(ToStd(trimmed));
  if (canonical.empty() || canonical[0] != '/') {
    if (error_code) *error_code = 2;
    if (error) *error = "源文件路径无效: " + raw_path;
    return false;
  }
  if (IsDeniedPath(canonical)) {
    if (error_code) *error_code = 4;
    if (error) *error = "拒绝访问受限系统或凭据路径: " + canonical;
    return false;
  }
  const int fd = ::open(canonical.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    const int saved_errno = errno;
    if (error_code) *error_code = (saved_errno == ENOENT) ? 5 : 4;
    if (error)
      *error = "无法打开源文件 (" + std::string(std::strerror(saved_errno)) + "): " + canonical;
    return false;
  }
  struct stat st {};
  if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
    ::close(fd);
    if (error_code) *error_code = 2;
    if (error) *error = "源路径不是普通文件: " + canonical;
    return false;
  }
  std::string opened_path = canonical;
  char fd_link[64];
  std::snprintf(fd_link, sizeof(fd_link), "/proc/self/fd/%d", fd);
  char resolved[PATH_MAX];
  const ssize_t n = ::readlink(fd_link, resolved, sizeof(resolved) - 1);
  if (n > 0) {
    resolved[n] = '\0';
    opened_path.assign(resolved, static_cast<size_t>(n));
  }
  ::close(fd);
  if (IsDeniedPath(opened_path)) {
    if (error_code) *error_code = 4;
    if (error) *error = "拒绝访问受限系统或凭据路径: " + opened_path;
    return false;
  }
  if (canonical_out) *canonical_out = opened_path;
  return true;
}

bool ValidateWriteTargetFile(const std::string& raw_path, std::string* canonical_out,
                             int* error_code, std::string* error) {
  const QString trimmed = ToQ(raw_path).trimmed();
  if (trimmed.isEmpty()) {
    if (error_code) *error_code = 2;
    if (error) *error = "目标文件路径不能为空";
    return false;
  }
  const std::string canonical = CanonicalizePath(ToStd(trimmed));
  if (canonical.empty() || canonical[0] != '/') {
    if (error_code) *error_code = 2;
    if (error) *error = "目标文件路径无效: " + raw_path;
    return false;
  }
  if (IsWriteDeniedPath(canonical)) {
    if (error_code) *error_code = 4;
    if (error) *error = "目标路径位于禁止写入的系统目录: " + canonical;
    return false;
  }
  const std::string base = ToStd(QFileInfo(ToQ(canonical)).fileName());
  if (base.empty() || base == "." || base == ".." || base[0] == '.') {
    if (error_code) *error_code = 4;
    if (error) *error = "目标文件名无效或不允许写入隐藏文件: " + canonical;
    return false;
  }
  struct stat st {};
  if (::lstat(canonical.c_str(), &st) == 0) {
    if (error_code) *error_code = 7;
    if (error) *error = "目标文件已存在，拒绝覆盖: " + canonical;
    return false;
  }
  if (canonical_out) *canonical_out = canonical;
  return true;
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

namespace internal {
std::vector<BlockDevice> ListBlockDevicesWithProbe(
    const DiskProbe& probe, const std::map<std::string, std::string>& occupied_by,
    std::string* error) {
  if (error) error->clear();
  std::string failure;
  QJsonDocument document;
  MountSnapshot mounts;
  const auto fail = [&]() -> std::vector<BlockDevice> {
    std::cerr << "dvagentd: disk discovery failed: " << failure << "; fallback=disabled\n";
    if (error) *error = "无法安全枚举磁盘: " + failure;
    return {};
  };
  if (!ReadMountedSources(probe.mountinfo_path, &mounts, &failure) ||
      !RunLsblk(probe, &document, &failure))
    return fail();
  const QJsonValue nodes = document.object().value(QStringLiteral("blockdevices"));
  if (!nodes.isArray()) {
    failure = "lsblk missing/invalid blockdevices";
    return fail();
  }
  for (const QJsonValue& node : nodes.toArray()) {
    if (!node.isObject() || !ValidateNode(node.toObject(), probe, &failure)) {
      if (failure.empty()) failure = "lsblk invalid device node";
      return fail();
    }
  }
  std::map<std::string, std::string> occupied = occupied_by;
  for (const auto& item : occupied_by) {
    // Preserve exact keys and recognize existing aliases without basename guessing.
    occupied.emplace(CanonicalizePath(item.first), item.second);
  }
  std::vector<BlockDevice> devices;
  for (const QJsonValue& node : nodes.toArray()) {
    CollectFromLsblkNode(node.toObject(), mounts, probe, occupied, &devices, {});
  }
  return devices;
}
}  // namespace internal

std::vector<BlockDevice> ListBlockDevices(const std::map<std::string, std::string>& occupied_by,
                                          std::string* error) {
  return internal::ListBlockDevicesWithProbe(internal::DiskProbe{}, occupied_by, error);
}

}  // namespace fs_browser
}  // namespace daemon_rt
