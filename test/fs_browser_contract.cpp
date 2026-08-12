// 服务端文件浏览的安全契约。
//
// 这个接口把守护进程（root）看到的文件树暴露给浏览器，用户随后会把选中的路径交给
// 加密/导入去读。因此拒绝清单是一道真实的边界：一旦能列出并选中
// <data_root>/session.json，"加密这个文件"就成了把守护进程自己的 access token
// 导出去的原语。软链绕过是最容易被忽略的那条路径，故单独覆盖。
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "bridge/app_paths.h"
#include "daemon/fs_browser.h"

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

}  // namespace

int main(int argc, char* argv[]) {
  const std::string data_dir = "/tmp/dv_fs_browser_contract_data";
  const QString sandbox = QStringLiteral("/tmp/dv_fs_browser_contract");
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
    CHECK_OR_FAIL(listing.parent == "/tmp", "parent should be the containing dir");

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

  QDir(sandbox).removeRecursively();
  QDir(QString::fromStdString(data_dir)).removeRecursively();
  std::cout << "fs_browser contract OK" << std::endl;
  return 0;
}
