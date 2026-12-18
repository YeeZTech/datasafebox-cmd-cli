// 服务端文件浏览的安全契约。
//
// 这个接口把守护进程（root）看到的文件树暴露给浏览器，用户随后会把选中的路径交给
// 加密/导入去读。因此拒绝清单是一道真实的边界：一旦能列出并选中
// <data_root>/session.json，"加密这个文件"就成了把守护进程自己的 access token
// 导出去的原语。软链绕过是最容易被忽略的那条路径，故单独覆盖。
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "bridge/app_paths.h"
#include "daemon/fs_browser.h"
#include "daemon/fs_browser_internal.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

using daemon_rt::fs_browser::DirListing;
using daemon_rt::fs_browser::ListOptions;

bool WriteFile(const QString& path, const char* content) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  file.write(content);
  return true;
}

bool HasEntryNamed(const DirListing& listing, const std::string& name) {
  return std::any_of(listing.entries.begin(), listing.entries.end(),
                     [&name](const daemon_rt::fs_browser::DirEntry& e) { return e.name == name; });
}

namespace fb = daemon_rt::fs_browser;

bool WriteBytes(const QString& path, const QByteArray& content) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(content) == content.size();
}

QJsonObject DiskNode(const char* name, const char* type, const char* identity,
                     const QJsonValue& fs = QJsonValue(QJsonValue::Null)) {
  return {{"name", name},
          {"kname", name},
          {"type", type},
          {"maj:min", identity},
          {"fstype", fs},
          {"mountpoint", QJsonValue(QJsonValue::Null)},
          {"size", "1073741824"},
          {"label", QJsonValue(QJsonValue::Null)},
          {"model", QJsonValue(QJsonValue::Null)},
          {"rm", false}};
}

struct DiskFixture {
  QTemporaryDir temp;
  fb::internal::DiskProbe probe;
  DiskFixture() {
    const std::string base = temp.path().toStdString();
    probe.lsblk_program = base + "/lsblk-fake";
    probe.mountinfo_path = base + "/mountinfo";
    probe.sys_class_block = base + "/sys";
    probe.device_root = base + "/dev";
    probe.start_timeout_ms = 1000;
    probe.finish_timeout_ms = 1000;
  }
  bool Script(const QByteArray& body) {
    const QString path = QString::fromStdString(probe.lsblk_program);
    return WriteBytes(path, "#!/bin/sh\n" + body) && ::chmod(path.toStdString().c_str(), 0700) == 0;
  }
  bool Mounts(const QByteArray& data = "1 0 0:99 / / rw - tmpfs rootfs rw\n") {
    return WriteBytes(QString::fromStdString(probe.mountinfo_path), data);
  }
  bool Json(const QJsonValue& nodes) {
    return WriteBytes(temp.path() + "/nodes.json",
                      QJsonDocument(QJsonObject{{"blockdevices", nodes}}).toJson());
  }
  bool Install(const QJsonObject& node) {
    const QString name = node.value("kname").toString();
    const QString sys = QString::fromStdString(probe.sys_class_block) + "/" + name;
    if (!QDir().mkpath(sys + "/holders") ||
        !WriteBytes(sys + "/dev", node.value("maj:min").toString().toUtf8()) ||
        !WriteBytes(QString::fromStdString(probe.device_root) + "/" + name, "regular fixture"))
      return false;
    for (const auto& value : node.value("children").toArray()) {
      const auto child = value.toObject();
      if (!Install(child)) return false;
      const QString child_name = child.value("kname").toString();
      if (child.value("type").toString() == "part") {
        if (!QDir().mkpath(sys + "/" + child_name) ||
            !WriteBytes(sys + "/" + child_name + "/partition", "1"))
          return false;
      } else if (!QDir().mkpath(sys + "/holders/" + child_name))
        return false;
    }
    return true;
  }
  bool Setup(const QJsonArray& nodes) {
    if (!temp.isValid() || !QDir().mkpath(QString::fromStdString(probe.sys_class_block)) ||
        !QDir().mkpath(QString::fromStdString(probe.device_root)) || !Mounts() || !Json(nodes))
      return false;
    for (const auto& node : nodes)
      if (!Install(node.toObject())) return false;
    // Exact production arguments: common EL8 columns, NAME/tree retained, no PATH.
    return Script(
        "[ \"$#\" = 5 ] && [ \"$1\" = -J ] && [ \"$2\" = -b ] && "
        "[ \"$3\" = --tree ] && [ \"$4\" = -o ] && "
        "[ \"$5\" = NAME,KNAME,SIZE,FSTYPE,LABEL,MOUNTPOINT,RM,MODEL,TYPE,MAJ:MIN ] "
        "|| exit 91\nexec /bin/cat '" +
        temp.path().toUtf8() + "/nodes.json'\n");
  }
  std::vector<fb::BlockDevice> List(std::string* error,
                                    const std::map<std::string, std::string>& occupied = {}) {
    return fb::internal::ListBlockDevicesWithProbe(probe, occupied, error);
  }
};

int DiskContracts() {
  std::string error;
  auto boot = DiskNode("vda1", "part", "252:1", "xfs");
  boot["mountpoint"] = "/boot";
  auto root = DiskNode("dm-0", "lvm", "253:0", "xfs");
  auto home = DiskNode("dm-1", "lvm", "253:1", "xfs");
  auto swap = DiskNode("dm-2", "lvm", "253:2", "swap");
  swap["mountpoint"] = "[SWAP]";
  auto lvm = DiskNode("vda2", "part", "252:2", "LVM2_member");
  lvm["children"] = QJsonArray{root, home, swap};
  auto disk = DiskNode("vda", "disk", "252:0");
  disk["model"] = "Virtual disk";
  disk["children"] = QJsonArray{boot, lvm};
  auto ext4 = DiskNode("vdb1", "part", "252:17", "ext4");
  ext4["label"] = "archive";
  ext4["size"] = 2147483648.0;
  ext4["rm"] = 1;
  auto blank = DiskNode("vdc", "disk", "252:32");
  auto blank_part = DiskNode("vdd1", "part", "252:49");
  {
    DiskFixture f;
    CHECK_OR_FAIL(f.Setup({disk, ext4, blank, blank_part}), "setup screenshot fixture");
    CHECK_OR_FAIL(f.Mounts("1 0 253:0 / / rw - xfs /dev/mapper/root-alias rw\n"
                           "2 1 253:1 / /home rw - xfs /dev/mapper/home-alias rw\n"),
                  "mounts");
    auto rows = f.List(&error);
    CHECK_OR_FAIL(error.empty() && rows.size() == 6, "screenshot discovery: " + error);
    CHECK_OR_FAIL(!rows[0].eligible && !rows[1].eligible && !rows[2].eligible,
                  "disk, mounted xfs boot and LVM root/home/swap must be disabled");
    CHECK_OR_FAIL(rows[1].fs_type == "xfs" && rows[2].fs_type == "LVM2_member" &&
                      rows[2].ineligible_reason == "已挂载于 /",
                  "preserve filesystem fields and descendant mount reason");
    CHECK_OR_FAIL(rows[1].model == "Virtual disk" && rows[3].eligible &&
                      rows[3].fs_type == "ext4" && rows[3].label == "archive" &&
                      rows[3].removable && rows[3].size_bytes == 2147483648ULL,
                  "independent ext4 and full fields");
    CHECK_OR_FAIL(rows[4].eligible && rows[5].eligible && rows[4].fs_type.empty(),
                  "complete blank disk and partition remain eligible");
    auto shortened = lvm;
    shortened.remove("children");
    CHECK_OR_FAIL(f.Json(QJsonArray{shortened}) && f.List(&error).empty() &&
                      error.find("holders") != std::string::npos,
                  "omitted LVM holders fail closed");
    auto no_parts = disk;
    no_parts.remove("children");
    CHECK_OR_FAIL(f.Json(QJsonArray{no_parts}) && f.List(&error).empty() &&
                      error.find("partitions") != std::string::npos,
                  "omitted partitions fail closed");
    auto malformed = root;
    malformed.remove("fstype");
    auto bad_lvm = lvm;
    bad_lvm["children"] = QJsonArray{malformed};
    CHECK_OR_FAIL(f.Json(QJsonArray{bad_lvm}) && f.List(&error).empty() &&
                      error.find("fstype") != std::string::npos,
                  "hidden LVM metadata must validate");
  }
  {
    // All lsblk mountpoints are null: only the nested mountinfo identity reveals
    // the home mount. A generic child-volume reason is not sufficient here.
    DiskFixture f;
    auto mapping = DiskNode("dm-3", "crypt", "253:3");
    mapping["children"] = QJsonArray{home};
    auto nested = lvm;
    nested["children"] = QJsonArray{mapping};
    CHECK_OR_FAIL(f.Setup({nested}), "setup nested home-only fixture");
    CHECK_OR_FAIL(f.Mounts("1 0 0:99 / / rw - tmpfs rootfs rw\n"
                           "2 1 253:1 / /home rw - xfs /dev/mapper/home-alias rw\n"),
                  "home-only identity mount");
    const auto rows = f.List(&error);
    CHECK_OR_FAIL(error.empty() && rows.size() == 1 && !rows[0].eligible &&
                      rows[0].ineligible_reason == "已挂载于 /home",
                  "nested mount must not degrade to generic child-volume exclusion");
  }
  std::cout << "disk screenshot/tree/fields/EL8 arguments contracts OK\n";
  {
    DiskFixture f;
    CHECK_OR_FAIL(f.Setup({ext4, blank}), "setup policy fixture");
    const std::string path = f.probe.device_root + "/vdb1";
    CHECK_OR_FAIL(f.Mounts("1 0 0:99 / / rw - tmpfs rootfs rw\n"
                           "2 1 252:17 / /media/with\\040space rw - ext4 /dev/alias rw\n"),
                  "identity mount fixture");
    auto rows = f.List(&error);
    CHECK_OR_FAIL(error.empty() && !rows[0].eligible && rows[0].mount_point == "/media/with space",
                  "direct mount identity and decoding");
    CHECK_OR_FAIL(f.Mounts(), "reset mounts");
    rows = f.List(&error, {{path, "INS"}, {f.probe.device_root + "/vdc", "PENDING"}});
    CHECK_OR_FAIL(error.empty() && !rows[0].eligible && !rows[1].eligible &&
                      rows[1].ineligible_reason.find("PENDING") != std::string::npos,
                  "occupied including not-started blank remains excluded");
    const QString alias = f.temp.path() + "/alias";
    CHECK_OR_FAIL(QFile::link(QString::fromStdString(path), alias), "create occupied alias");
    rows = f.List(&error, {{alias.toStdString(), "ALIAS"}});
    CHECK_OR_FAIL(error.empty() && !rows[0].eligible &&
                      rows[0].ineligible_reason.find("ALIAS") != std::string::npos,
                  "resolvable occupied alias remains excluded");
    auto display = ext4;
    display["name"] = "└─not-a-device-path";
    display["rm"] = "1";
    CHECK_OR_FAIL(f.Json(QJsonArray{display}), "display name fixture");
    rows = f.List(&error);
    CHECK_OR_FAIL(error.empty() && rows[0].path == path && rows[0].eligible && rows[0].removable,
                  "path comes from KNAME not arbitrary NAME tree display");
    for (const char* fs : {"crypto_LUKS", "xfs", "swap"}) {
      auto node = ext4;
      node["fstype"] = fs;
      CHECK_OR_FAIL(f.Json(QJsonArray{node}), "unsupported fs fixture");
      rows = f.List(&error);
      CHECK_OR_FAIL(error.empty() && !rows[0].eligible && rows[0].fs_type == fs,
                    "unsupported filesystem remains excluded");
    }
    for (const char* size : {"0", "16777216"}) {
      auto node = ext4;
      node["size"] = size;
      CHECK_OR_FAIL(f.Json(QJsonArray{node}), "size fixture");
      rows = f.List(&error);
      CHECK_OR_FAIL(error.empty() && !rows[0].eligible, "zero/small disks excluded");
    }
  }
  std::cout << "disk policy/mount identity/occupied aliases contracts OK\n";
  {
    DiskFixture f;
    CHECK_OR_FAIL(f.Setup({blank}), "setup metadata failures");
    for (const char* key : {"name", "kname", "type", "maj:min", "size", "fstype", "mountpoint",
                            "label", "model", "rm"}) {
      auto missing = blank;
      missing.remove(key);
      CHECK_OR_FAIL(f.Json(QJsonArray{missing}) && f.List(&error).empty() && !error.empty(),
                    std::string("missing field must fail closed: ") + key);
      auto wrong = blank;
      wrong[key] = QJsonArray{};
      CHECK_OR_FAIL(f.Json(QJsonArray{wrong}) && f.List(&error).empty() && !error.empty(),
                    std::string("wrong field type must fail closed: ") + key);
    }
    for (const auto& child :
         {QJsonValue(QJsonValue::Null), QJsonValue(QJsonObject{}), QJsonValue("invalid")}) {
      auto malformed = blank;
      malformed["children"] = child;
      CHECK_OR_FAIL(f.Json(QJsonArray{malformed}) && f.List(&error).empty() && !error.empty(),
                    "malformed children fail closed");
    }
    auto leaf = blank;
    leaf["children"] = QJsonArray{};
    CHECK_OR_FAIL(f.Json(QJsonArray{leaf}) && f.List(&error).size() == 1 && error.empty(),
                  "explicit empty child array is a valid leaf");
    auto bad_child = blank;
    bad_child["children"] = QJsonArray{1};
    CHECK_OR_FAIL(f.Json(QJsonArray{bad_child}) && f.List(&error).empty() && !error.empty(),
                  "non-object child must not be silently ignored");
    auto bad_path = blank;
    bad_path["kname"] = "../../real-device";
    CHECK_OR_FAIL(f.Json(QJsonArray{bad_path}) && f.List(&error).empty() && !error.empty(),
                  "invalid KNAME cannot escape fixture/device root");
    CHECK_OR_FAIL(f.Json(QJsonArray{blank}), "restore valid JSON");
    const QString dev = QString::fromStdString(f.probe.sys_class_block) + "/vdc/dev";
    CHECK_OR_FAIL(WriteBytes(dev, "999:9") && f.List(&error).empty() && !error.empty(),
                  "sysfs identity mismatch must fail closed");
    CHECK_OR_FAIL(QFile::remove(dev) && f.List(&error).empty() && !error.empty(),
                  "missing sysfs identity must fail closed");
    CHECK_OR_FAIL(WriteBytes(dev, "252:32"), "restore sysfs identity");
    CHECK_OR_FAIL(QDir().rmdir(QString::fromStdString(f.probe.sys_class_block) + "/vdc/holders") &&
                      f.List(&error).empty() && error.find("holders") != std::string::npos,
                  "missing holders must not mean no holders");
  }
  {
    DiskFixture f;
    CHECK_OR_FAIL(f.Setup({blank}), "setup mount failures");
    for (const QByteArray& mounts :
         {QByteArray(), QByteArray("bad record\n"),
          QByteArray("1 0 0:99 / /not-root rw - tmpfs rootfs rw\n"),
          QByteArray("1 0 0:99 / /bad\\999path rw - tmpfs rootfs rw\n")}) {
      CHECK_OR_FAIL(f.Mounts(mounts) && f.List(&error).empty() && !error.empty(),
                    "empty/malformed/rootless mount snapshots fail closed");
    }
    CHECK_OR_FAIL(QFile::remove(QString::fromStdString(f.probe.mountinfo_path)) &&
                      f.List(&error).empty() && error.find("mountinfo") != std::string::npos,
                  "unavailable mountinfo fails closed");
  }
  {
    DiskFixture f;
    CHECK_OR_FAIL(f.Setup({blank}), "setup process failures");
    for (const QByteArray& json :
         {QByteArray("{"), QByteArray("[]"), QByteArray("{}"),
          QByteArray("{\"blockdevices\":null}"), QByteArray("{\"blockdevices\":[1]}")}) {
      CHECK_OR_FAIL(WriteBytes(f.temp.path() + "/nodes.json", json) && f.List(&error).empty() &&
                        !error.empty(),
                    "invalid/truncated JSON fails closed");
    }
    CHECK_OR_FAIL(f.Json(QJsonArray{}), "valid empty inventory");
    CHECK_OR_FAIL(f.List(&error).empty() && error.empty(),
                  "confirmed empty inventory is not failure");
    CHECK_OR_FAIL(f.Script("printf 'probe-failed\\nsecond-line' >&2\nexit 7\n"), "nonzero fake");
    std::ostringstream diagnostics;
    auto* saved = std::cerr.rdbuf(diagnostics.rdbuf());
    auto rows = f.List(&error);
    std::cerr.rdbuf(saved);
    CHECK_OR_FAIL(
        rows.empty() && error.find("exit=7") != std::string::npos &&
            diagnostics.str().find("stderr=probe-failed second-line") != std::string::npos &&
            diagnostics.str().find("fallback=disabled") != std::string::npos,
        "bounded process diagnostics and disabled fallback");
    CHECK_OR_FAIL(f.Script("kill -KILL $$\n") && f.List(&error).empty() &&
                      error.find("abnormal=1") != std::string::npos,
                  "abnormal process exit");
    f.probe.finish_timeout_ms = 100;
    CHECK_OR_FAIL(f.Script("echo $$ > '" + f.temp.path().toUtf8() + "/pid'\nwhile :; do :; done\n"),
                  "timeout fake");
    CHECK_OR_FAIL(f.List(&error).empty() && error.find("timeout") != std::string::npos,
                  "process timeout fails closed");
    QFile pid(f.temp.path() + "/pid");
    CHECK_OR_FAIL(pid.open(QIODevice::ReadOnly), "fake process pid file");
    bool pid_ok = false;
    const int child = pid.readAll().trimmed().toInt(&pid_ok);
    CHECK_OR_FAIL(pid_ok && child > 1 && ::kill(child, 0) == -1 && errno == ESRCH,
                  "timed-out fake process must be killed and reaped");
    // Zero grace deterministically exercises production ownership transfer.
    // No list call or caller Qt event loop is needed to finish delayed cleanup.
    f.probe.kill_timeout_ms = 0;
    QElapsedTimer elapsed;
    elapsed.start();
    CHECK_OR_FAIL(f.List(&error).empty() && error.find("cleanup=supervised") != std::string::npos &&
                      elapsed.elapsed() < 1000,
                  "post-kill handoff must return within a bound");
    pid.close();
    CHECK_OR_FAIL(pid.open(QIODevice::ReadOnly), "supervised child pid");
    const int delayed = pid.readAll().trimmed().toInt(&pid_ok);
    CHECK_OR_FAIL(pid_ok && delayed > 1, "valid supervised child pid");
    QElapsedTimer cleanup;
    cleanup.start();
    while (::kill(delayed, 0) == 0 && cleanup.elapsed() < 2000) QThread::msleep(10);
    CHECK_OR_FAIL(::kill(delayed, 0) == -1 && errno == ESRCH,
                  "supervisor must reap the child without another list call or Qt event loop");
    CHECK_OR_FAIL(f.Setup({blank}), "restore successful probe");
    CHECK_OR_FAIL(f.List(&error).size() == 1 && error.empty(),
                  "discovery resumes after delayed cleanup");
    f.probe.kill_timeout_ms = 200;
    f.probe.finish_timeout_ms = 1000;
    CHECK_OR_FAIL(WriteBytes(QString::fromStdString(f.probe.lsblk_program),
                             "#!/nonexistent-dv-synthetic-interpreter\n") &&
                      ::chmod(f.probe.lsblk_program.c_str(), 0700) == 0 && f.List(&error).empty() &&
                      error.find("exec errno=") != std::string::npos,
                  "executable with unavailable interpreter fails closed and is reaped");
    CHECK_OR_FAIL(f.Setup({blank}), "prepare bounded output fixture");
    CHECK_OR_FAIL(WriteBytes(f.temp.path() + "/nodes.json", QByteArray(8 * 1024 * 1024 + 1, 'x')) &&
                      f.List(&error).empty() && error.find("output limit") != std::string::npos,
                  "oversized process output fails closed without unbounded buffering");
    CHECK_OR_FAIL(QFile::remove(QString::fromStdString(f.probe.lsblk_program)) &&
                      f.List(&error).empty() && error.find("start failed") != std::string::npos,
                  "unavailable executable fails closed without sysfs fallback");
  }
  std::cout << "disk metadata/mount/process/JSON/diagnostics/reaping contracts OK\n";
  return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
  QTemporaryDir owned(QStringLiteral("/tmp/dv-fs-browser-XXXXXX"));
  CHECK_OR_FAIL(owned.isValid(), "unique test root");
  const std::string data_dir = (owned.path() + "/data").toStdString();
  const QString sandbox = owned.path() + "/browse";
  ::setenv("DV_DATA_DIR", data_dir.c_str(), 1);
  QCoreApplication app(argc, argv);  // app_paths / QDir 需要 Qt 运行时

  QDir(sandbox).removeRecursively();
  CHECK_OR_FAIL(QDir().mkpath(sandbox), "failed to create the sandbox dir");
  CHECK_OR_FAIL(QDir().mkpath(app_paths::DataRoot()), "failed to create the fake data root");
  CHECK_OR_FAIL(WriteFile(app_paths::DataRoot() + QStringLiteral("/session.json"), "{}"),
                "failed to create the fake session.json");

  // ---- 规范化：不存在的尾段也要能正常解析 ----
  {
    const std::string resolved =
        daemon_rt::fs_browser::CanonicalizePath(sandbox.toStdString() + "/nope/deeper.txt");
    CHECK_OR_FAIL(resolved == sandbox.toStdString() + "/nope/deeper.txt",
                  "a non-existent tail should still normalize, got: " + resolved);
    // 回退到最长存在前缀后仍要消掉 ".." 之类的冗余段。
    const std::string dotted =
        daemon_rt::fs_browser::CanonicalizePath(sandbox.toStdString() + "/a/../b.txt");
    CHECK_OR_FAIL(dotted == sandbox.toStdString() + "/b.txt",
                  "'..' should be collapsed, got: " + dotted);
  }

  // ---- 拒绝清单：直接命中 ----
  {
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath(app_paths::DataRoot().toStdString()),
                  "the daemon data root must be denied");
    CHECK_OR_FAIL(
        daemon_rt::fs_browser::IsDeniedPath(app_paths::DataRoot().toStdString() + "/session.json"),
        "session.json must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/proc/self"), "/proc must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/sys/block"), "/sys must be denied");
    CHECK_OR_FAIL(!daemon_rt::fs_browser::IsDeniedPath(sandbox.toStdString()),
                  "an ordinary directory must not be denied");
    // 前缀比较必须按分段进行，否则 /proc-notreally 会被 /proc 误伤。
    CHECK_OR_FAIL(!daemon_rt::fs_browser::IsDeniedPath("/procfs-backup"),
                  "a same-prefix sibling must not be denied");

    // 系统凭据与引导链：守护进程是 root，不挡等于开放任意读。
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/etc/shadow"), "/etc must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/boot/grub"), "/boot must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/var/lib/anything"),
                  "/var/lib must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/var/log/syslog"),
                  "/var/log must be denied");
    // 同样按分段比较，/etcetera 不该被 /etc 误伤。
    CHECK_OR_FAIL(!daemon_rt::fs_browser::IsDeniedPath("/etcetera/notes.txt"),
                  "/etcetera must not be denied by the /etc rule");

    // 凭据目录出现在任意深度都要挡，靠前缀列表穷举不完。
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/root/.ssh"), "/root/.ssh must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/home/alice/.ssh/id_rsa"),
                  "a home .ssh key must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/home/alice/work/.aws/credentials"),
                  "a nested .aws directory must be denied");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath("/home/bob/.gnupg"),
                  "/home/bob/.gnupg must be denied");
    // 只匹配完整的一段：.sshconfig / my.ssh.notes 都是普通文件名。
    CHECK_OR_FAIL(!daemon_rt::fs_browser::IsDeniedPath("/home/alice/.sshrc"),
                  ".sshrc must not be denied");
    CHECK_OR_FAIL(!daemon_rt::fs_browser::IsDeniedPath("/home/alice/ssh"),
                  "a plain 'ssh' directory must not be denied");
    // 用户的普通业务目录必须仍然可达——这次收紧是黑名单，不是白名单。
    CHECK_OR_FAIL(!daemon_rt::fs_browser::IsDeniedPath("/home/alice/docs/a.txt"),
                  "an ordinary user file must remain browsable");
  }

  // ---- 拒绝清单：软链绕过 ----
  // 这是最关键的一条：/tmp/x -> <data_root> 时，按"请求的路径"判定会放行，
  // 必须按 realpath 之后的路径判定才挡得住。
  {
    const QString link = sandbox + QStringLiteral("/sneaky");
    CHECK_OR_FAIL(
        ::symlink(app_paths::DataRoot().toStdString().c_str(), link.toStdString().c_str()) == 0,
        "failed to create the symlink into the data root");
    CHECK_OR_FAIL(daemon_rt::fs_browser::IsDeniedPath(
                      daemon_rt::fs_browser::CanonicalizePath(link.toStdString())),
                  "a symlink into the data root must be denied after resolution");

    // 列出 sandbox 时，这条软链条目本身也不能出现在结果里。
    DirListing listing;
    int code = 0;
    std::string error;
    CHECK_OR_FAIL(daemon_rt::fs_browser::ListDirectory(sandbox.toStdString(), ListOptions(),
                                                       &listing, &code, &error),
                  "listing the sandbox should succeed: " + error);
    CHECK_OR_FAIL(!HasEntryNamed(listing, "sneaky"),
                  "an entry resolving into the data root must be filtered out");
    QFile::remove(link);
  }

  // ---- 列目录：直接列被拒目录要报错，而不是回空 ----
  {
    DirListing listing;
    int code = 0;
    std::string error;
    CHECK_OR_FAIL(!daemon_rt::fs_browser::ListDirectory(app_paths::DataRoot().toStdString(),
                                                        ListOptions(), &listing, &code, &error),
                  "listing the data root must fail");
    CHECK_OR_FAIL(code == 4,
                  "a denied directory should report code 4, got " + std::to_string(code));
  }
  {
    DirListing listing;
    int code = 0;
    std::string error;
    CHECK_OR_FAIL(!daemon_rt::fs_browser::ListDirectory(sandbox.toStdString() + "/missing",
                                                        ListOptions(), &listing, &code, &error),
                  "listing a missing directory must fail");
    CHECK_OR_FAIL(code == 5, "a missing path should report code 5, got " + std::to_string(code));
  }

  // ---- 隐藏文件与后缀过滤 ----
  {
    CHECK_OR_FAIL(WriteFile(sandbox + QStringLiteral("/visible.txt"), "x"), "write visible.txt");
    CHECK_OR_FAIL(WriteFile(sandbox + QStringLiteral("/.hidden"), "x"), "write .hidden");
    CHECK_OR_FAIL(WriteFile(sandbox + QStringLiteral("/data.sealed"), "x"), "write data.sealed");
    CHECK_OR_FAIL(WriteFile(sandbox + QStringLiteral("/UPPER.SEALED"), "x"), "write UPPER.SEALED");
    CHECK_OR_FAIL(QDir().mkpath(sandbox + QStringLiteral("/subdir")), "mkdir subdir");

    DirListing listing;
    int code = 0;
    std::string error;
    ListOptions options;
    CHECK_OR_FAIL(daemon_rt::fs_browser::ListDirectory(sandbox.toStdString(), options, &listing,
                                                       &code, &error),
                  "default listing should succeed: " + error);
    CHECK_OR_FAIL(HasEntryNamed(listing, "visible.txt"), "visible.txt should be listed");
    CHECK_OR_FAIL(!HasEntryNamed(listing, ".hidden"), "hidden files are off by default");
    CHECK_OR_FAIL(listing.parent == owned.path().toStdString(),
                  "parent should be the containing dir");

    options.show_hidden = true;
    CHECK_OR_FAIL(daemon_rt::fs_browser::ListDirectory(sandbox.toStdString(), options, &listing,
                                                       &code, &error),
                  "listing with hidden should succeed");
    CHECK_OR_FAIL(HasEntryNamed(listing, ".hidden"), ".hidden should appear once enabled");

    options = ListOptions();
    options.name_filter = ".sealed";
    CHECK_OR_FAIL(daemon_rt::fs_browser::ListDirectory(sandbox.toStdString(), options, &listing,
                                                       &code, &error),
                  "filtered listing should succeed");
    CHECK_OR_FAIL(!HasEntryNamed(listing, "visible.txt"), "the suffix filter should drop .txt");
    CHECK_OR_FAIL(HasEntryNamed(listing, "data.sealed"), "data.sealed should survive the filter");
    // 大小写不敏感：用户从 Windows 拷来的 .SEALED 同样要能选到。
    CHECK_OR_FAIL(HasEntryNamed(listing, "UPPER.SEALED"),
                  "the suffix filter must be case-insensitive");
    // 目录永远不受后缀过滤影响，否则没法往下走。
    CHECK_OR_FAIL(HasEntryNamed(listing, "subdir"), "directories must ignore the suffix filter");

    options = ListOptions();
    options.dirs_only = true;
    CHECK_OR_FAIL(daemon_rt::fs_browser::ListDirectory(sandbox.toStdString(), options, &listing,
                                                       &code, &error),
                  "dirs-only listing should succeed");
    CHECK_OR_FAIL(HasEntryNamed(listing, "subdir"), "subdir should be listed");
    CHECK_OR_FAIL(!HasEntryNamed(listing, "data.sealed"), "dirs_only must drop regular files");
  }

  // ---- P0 读写路径守卫契约 ----
  {
    // 写禁区：系统可执行、systemd、cron、opt、根目录一律拒绝
    for (const char* bad :
         {"/", "/usr/lib/systemd/system/evil.service", "/lib/systemd/system/x.service",
          "/usr/local/bin/tool", "/var/spool/cron/crontabs/root", "/opt/datasafebox-cmd-cli/x",
          "/etc/passwd", "/root/.ssh/authorized_keys"}) {
      CHECK_OR_FAIL(fb::IsWriteDeniedPath(bad),
                    std::string("IsWriteDeniedPath must reject ") + bad);
    }
    CHECK_OR_FAIL(!fb::IsWriteDeniedPath(sandbox.toStdString() + "/out.sealed"),
                  "normal sandbox path must be allowed for write");

    // .sealed 命名判定
    CHECK_OR_FAIL(fb::IsSealedFileName("/tmp/report.sealed"), "report.sealed must pass");
    CHECK_OR_FAIL(fb::IsSealedFileName("/tmp/REPORT.SEALED"), "REPORT.SEALED must pass");
    CHECK_OR_FAIL(!fb::IsSealedFileName("/tmp/.sealed"), "bare .sealed must fail");
    CHECK_OR_FAIL(!fb::IsSealedFileName("/tmp/plain.txt"), "plain.txt must fail");

    // 源文件校验：普通文件放行；系统禁区软链、凭据软链、目录、FIFO 拒绝
    std::string canonical_src;
    int code = 0;
    std::string error;
    const std::string ok_src = (sandbox + QStringLiteral("/data.sealed")).toStdString();
    CHECK_OR_FAIL(fb::ValidateRegularSourceFile(ok_src, &canonical_src, &code, &error),
                  "regular source file should validate: " + error);

    const std::string link_to_etc = (sandbox + QStringLiteral("/etc_link.sealed")).toStdString();
    CHECK_OR_FAIL(::symlink("/etc/passwd", link_to_etc.c_str()) == 0, "symlink /etc/passwd");
    CHECK_OR_FAIL(!fb::ValidateRegularSourceFile(link_to_etc, &canonical_src, &code, &error),
                  "symlink to /etc/passwd must be rejected");
    CHECK_OR_FAIL(code == 4, "symlink to /etc/passwd must return code 4");

    const std::string fifo_path = (sandbox + QStringLiteral("/pipe.sealed")).toStdString();
    CHECK_OR_FAIL(::mkfifo(fifo_path.c_str(), 0600) == 0, "mkfifo");
    CHECK_OR_FAIL(!fb::ValidateRegularSourceFile(fifo_path, &canonical_src, &code, &error),
                  "FIFO must be rejected as non-regular source");
    CHECK_OR_FAIL(
        !fb::ValidateRegularSourceFile(sandbox.toStdString(), &canonical_src, &code, &error),
        "directory must be rejected as source");

    // 写目标校验：不存在的普通路径放行；已存在文件、已存在软链、隐藏文件、系统目录拒绝
    std::string canonical_dst;
    const std::string fresh_dst = (sandbox + QStringLiteral("/brand_new.sealed")).toStdString();
    CHECK_OR_FAIL(fb::ValidateWriteTargetFile(fresh_dst, &canonical_dst, &code, &error),
                  "fresh target should validate: " + error);
    CHECK_OR_FAIL(!fb::ValidateWriteTargetFile(ok_src, &canonical_dst, &code, &error),
                  "existing regular target must be rejected (no overwrite)");
    CHECK_OR_FAIL(code == 7, "existing target must return code 7");
    CHECK_OR_FAIL(!fb::ValidateWriteTargetFile(link_to_etc, &canonical_dst, &code, &error),
                  "existing symlink target must be rejected");
    CHECK_OR_FAIL(!fb::ValidateWriteTargetFile((sandbox + QStringLiteral("/.bashrc")).toStdString(),
                                               &canonical_dst, &code, &error),
                  "leading-dot target must be rejected");
    CHECK_OR_FAIL(
        !fb::ValidateWriteTargetFile("/usr/local/bin/evil.sealed", &canonical_dst, &code, &error),
        "system bin target must be rejected");

    // 默认接收目录：新建 <HOME>/dv-downloads 且权限为 0700，软链则拒绝
    {
      const QByteArray prev_home = qgetenv("HOME");
      QTemporaryDir fake_home;
      CHECK_OR_FAIL(fake_home.isValid(), "create fake_home");
      qputenv("HOME", fake_home.path().toUtf8());
      const std::string recv_dir = fb::DefaultReceiveDir();
      CHECK_OR_FAIL(
          recv_dir == fb::CanonicalizePath(fake_home.path().toStdString()) + "/dv-downloads",
          "DefaultReceiveDir mismatch: " + recv_dir);
      struct stat st {};
      CHECK_OR_FAIL(
          ::lstat(recv_dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 0777) == 0700,
          "DefaultReceiveDir must be 0700 dir");
      // Replace with symlink -> must refuse
      CHECK_OR_FAIL(::rmdir(recv_dir.c_str()) == 0, "rmdir recv_dir");
      CHECK_OR_FAIL(::symlink("/tmp", recv_dir.c_str()) == 0, "symlink recv_dir");
      CHECK_OR_FAIL(fb::DefaultReceiveDir().empty(), "DefaultReceiveDir must reject symlink");
      if (prev_home.isEmpty())
        qunsetenv("HOME");
      else
        qputenv("HOME", prev_home);
    }
  }

  CHECK_OR_FAIL(DiskContracts() == 0, "disk discovery contracts");
  std::cout << "fs_browser contract OK" << std::endl;
  return 0;
}
