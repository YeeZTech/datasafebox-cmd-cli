#include "daemon/dvagent_daemon.h"

#include <QDir>
#include <QFileInfo>
#include <QString>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>

#include <fcntl.h>
#include <grp.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bridge/app_paths.h"
#include "config/cli_config.h"
#include "dscc/core/kernel/trammel_client.h"

namespace daemon_rt {
namespace {

// 可视化网关 dvwebd 以非 root 身份运行，需要能连接本守护进程的套接字。为此在系统
// 存在 dvweb 组时，把套接字目录/套接字授予该组（0750/0660）而非仅属主可用。
// 组不存在时保持原有的 0700/0600 —— 未安装 WebUI 的部署不因此放宽任何权限。
constexpr const char* kWebGroupName = "dvweb";
constexpr const char* kDefaultSocketDir = "/run/dvagent";

// 返回 dvweb 组的 gid；不存在返回 static_cast<gid_t>(-1)。
gid_t LookupWebGroup() {
  const struct group* entry = ::getgrnam(kWebGroupName);
  return entry != nullptr ? entry->gr_gid : static_cast<gid_t>(-1);
}

std::string StripTrailingSlashes(std::string path) {
  while (path.size() > 1 && path.back() == '/') {
    path.pop_back();
  }
  return path;
}

}  // namespace

bool IsSystemSocketDirRequiringRoot(const std::string& socket_dir, uid_t effective_uid) {
  if (effective_uid == 0) {
    return false;
  }
  const std::string normalized = StripTrailingSlashes(socket_dir);
  const std::string prefix = std::string(kDefaultSocketDir) + "/";
  return normalized == kDefaultSocketDir || normalized.rfind(prefix, 0) == 0;
}

DvAgentDaemon::DvAgentDaemon() = default;

DvAgentDaemon::~DvAgentDaemon() {
  if (server_) {
    // Bounded deadline so an attached StreamEvents/StreamInstanceStatus client
    // (whose loop polls cancellation every 500ms) can't stall teardown.
    server_->Shutdown(std::chrono::system_clock::now() + std::chrono::seconds(3));
    server_->Wait();
  }
  // Stop receiving kernel events before tearing the bridge down.
  kernel_.Close();
  // Shut the CoreLib engine down on the bridge thread (UserAssets is affine to
  // it) before the executor thread and QCoreApplication are destroyed.
  if (bridge_) {
    executor_.RunVoid([this]() { bridge_->Shutdown(); });
  }
  if (lock_fd_ >= 0) {
    ::flock(lock_fd_, LOCK_UN);
    ::close(lock_fd_);
    lock_fd_ = -1;
  }
  if (!socket_path_.empty()) {
    ::unlink(socket_path_.c_str());
  }
}

bool DvAgentDaemon::Start(const std::string& socket_path, std::string* error,
                          bool* report_to_sentry) {
  if (report_to_sentry) {
    *report_to_sentry = true;
  }
  socket_path_ = socket_path;

  const QString socket_dir = QFileInfo(QString::fromStdString(socket_path)).absolutePath();
  const std::string socket_dir_path = socket_dir.toStdString();
  if (IsSystemSocketDirRequiringRoot(socket_dir_path, ::geteuid())) {
    if (error) {
      *error = "dvagentd 需要以 root 身份运行（默认套接字目录 " + socket_dir_path +
               " 仅限 root 管理），请通过 systemctl start dvagent 或 root 身份启动";
    }
    if (report_to_sentry) {
      *report_to_sentry = false;
    }
    return false;
  }

  QString data_error;
  if (!app_paths::EnsureDataRoot(&data_error)) {
    if (error) *error = data_error.toStdString();
    return false;
  }

  // Single-instance: exclusive flock on a lock file beside the socket.
  //
  // Access control is filesystem permissions only — there is no SO_PEERCRED
  // check on the connection, and an earlier version of this comment claimed
  // otherwise. Stating the real rule matters, because the two are not
  // equivalent: the directory/socket are 0700/0600 (owner, i.e. root) unless a
  // `dvweb` group exists, and when it does they become 0750/0660, which
  // deliberately lets every member of that group drive this daemon. Since the
  // daemon performs privileged work on their behalf (luksFormat, mount,
  // decrypt), membership in `dvweb` is equivalent to root over safebox data.
  // That is the intended trust model for the WebUI deployment; it is not a
  // "same user or root" restriction, and provisioning must treat the group as
  // a privileged one.
  if (!QDir().mkpath(socket_dir)) {
    const int mkpath_errno = errno;
    const bool non_root_perm =
        (mkpath_errno == EACCES || mkpath_errno == EPERM) && ::geteuid() != 0;
    if (error) {
      *error = "无法创建套接字目录: " + socket_dir_path;
      if (non_root_perm) {
        *error += "（请以 root 身份或通过 systemctl start dvagent 运行）";
      }
    }
    if (non_root_perm && report_to_sentry) {
      *report_to_sentry = false;
    }
    return false;
  }
  // 目录权限：默认仅属主(root)可进入；存在 dvweb 组时放行该组，供 dvwebd 连接。
  const gid_t web_gid = LookupWebGroup();
  if (web_gid != static_cast<gid_t>(-1)) {
    if (::chown(socket_dir_path.c_str(), static_cast<uid_t>(-1), web_gid) == 0) {
      ::chmod(socket_dir_path.c_str(), 0750);
    } else {
      // 改组失败就退回最严格的权限，绝不留下"组可进入但组不对"的中间态。
      std::cerr << "dvagentd: 无法将套接字目录授予 " << kWebGroupName
                << " 组，回退为仅 root 可访问: " << std::strerror(errno) << std::endl;
      ::chmod(socket_dir_path.c_str(), 0700);
    }
  } else {
    ::chmod(socket_dir_path.c_str(), 0700);
  }

  const std::string lock_path = socket_dir_path + "/dvagentd.lock";
  lock_fd_ = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0600);
  if (lock_fd_ < 0) {
    const int open_errno = errno;
    const bool non_root_perm = (open_errno == EACCES || open_errno == EPERM) && ::geteuid() != 0;
    if (error) {
      *error = "无法打开锁文件 " + lock_path + ": " + std::strerror(open_errno);
      if (non_root_perm) {
        *error += "（请以 root 身份或通过 systemctl start dvagent 运行）";
      }
    }
    if (non_root_perm && report_to_sentry) {
      *report_to_sentry = false;
    }
    return false;
  }
  if (::flock(lock_fd_, LOCK_EX | LOCK_NB) != 0) {
    const int flock_errno = errno;
    ::close(lock_fd_);
    lock_fd_ = -1;
    if (flock_errno == EWOULDBLOCK || flock_errno == EAGAIN) {
      if (error) *error = "另一个 dvagentd 实例已在运行";
      if (report_to_sentry) {
        *report_to_sentry = false;
      }
      return false;
    }
    if (error) {
      *error = "无法锁定锁文件 " + lock_path + ": " + std::strerror(flock_errno);
    }
    return false;
  }

  // Compose the CoreLib host on the dedicated bridge thread so UserAssets/WCDB
  // are created with that thread's affinity.
  // bridge_ no longer freezes the environment: it resolves meta-db / data-root /
  // server URL live from app_paths / cli_config at use time, so the daemon follows
  // `dv config use <env>` (config.ini) without a restart — and self-heals if it
  // started before config.ini was readable (e.g. at boot, defaulting to prod).
  const QString api_base = QLatin1String(cli_config::CurrentProfile().api_base_url);
  executor_.RunVoid([&]() {
    bridge_ = std::make_unique<bridge::DsccBridge>();
    bridge_->SetDataChangeCallback([this](const bridge::DataChangeNotification& notice) {
      dvagent::v1::DataChangeEvent ev;
      ev.set_kind(notice.kind.toStdString());
      ev.set_event_type(notice.event_type.toStdString());
      ev.set_message_code(notice.message_code.toStdString());
      ev.set_message(notice.message.toStdString());
      dispatcher_.OnDataChange(ev);
    });
    // backend_ (auth-side queries, e.g. CheckArrears) is constructed for the env
    // resolved at start; it is not on the domain/data path. Env switches take
    // effect for it on the next daemon restart.
    backend_ = std::make_unique<bridge::BackendClient>(api_base);
  });

  dispatcher_.SetMonitor(&monitor_);
  // Destination (2): turn each kernel interception into an application-layer
  // notification. It is journaled here (visible via `journalctl -u dvagent`);
  // forwarding to the CoreLib message centre / server depends on a server-side
  // ingest endpoint and is a follow-up. Destination (1) already surfaces the
  // same event live to `dv events` subscribers.
  dispatcher_.SetNotifySink([](const TrammelEvent& ev) {
    static const char* kTypeText[] = {"域内文件读写被拒", "数据外泄被拒", "网络访问被拒", "IPC被拒",
                                      "ptrace被拒"};
    const char* text = (ev.type >= 0 && ev.type < 5) ? kTypeText[ev.type] : "未知事件";
    std::cerr << "[内核事件] " << text << " pid=" << ev.pid << " 域ID=" << ev.domain_id
              << (ev.exec_path.empty() ? "" : " 进程=" + ev.exec_path)
              << (ev.file_path.empty() ? "" : " 文件=" + ev.file_path) << std::endl;
  });
  service_ =
      std::make_unique<DvAgentServiceImpl>(executor_, *bridge_, *backend_, dispatcher_, monitor_);
  service_->RestoreSession();

  // 传输流水的写入口。TransferManager 跑在传输工作线程上，而流水现在落在 CoreLib
  // 的 domain.db 里——线程亲和，且必须与其它 CoreLib 操作串行化。因此这里装一个
  // 会自己进 executor_ 的 sink，把线程切换与串行化留在守护进程侧，管理器本身仍
  // 不认识 CoreLib。
  //
  // 写不进去只记日志：流水是事后审计用的，传输本身已经完成或失败，不该被它改写。
  TransferManager::Instance().SetRecordSink([this](const TransferRecordUpdate& update) {
    if (!service_->WriteTransferRecord(update)) {
      std::cerr << "dvagentd: 传输流水未写入: " << update.file_name.toStdString() << std::endl;
    }
  });

  // Event face: join the kernel netlink "events" group. Best-effort — the
  // daemon still serves RPCs when the kernel module is absent.
  kernel_.SetEventCallback([this](const TrammelEvent& ev) { dispatcher_.OnKernelEvent(ev); });
  std::string kernel_error;
  if (!kernel_.Open(&kernel_error)) {
    std::cerr << "dvagentd: 内核事件通道未连接: " << kernel_error << std::endl;
  }
  // 守护进程照常起来（登录、查询、删除仍要能用），但安全域操作会在 RPC 门禁处被逐个
  // 拒绝。启动时先在 journal 里讲清楚，免得只能从某条失败的命令倒推原因。
  dscc::Notification kernel_readiness;
  if (!dscc::kernel::GetTrammelClient().CheckReady(kernel_readiness)) {
    std::cerr
        << "dvagentd: 内核安全模块未就绪，创建/启动实例、导入导出、白名单与审批放行都将被拒绝: "
        << kernel_readiness.DefaultText().trimmed().toStdString() << std::endl;
  }

  // Bind the UDS. umask(0077) closes the window between socket creation and
  // chmod so it is never momentarily world-connectable.
  ::unlink(socket_path.c_str());
  const mode_t old_umask = ::umask(0077);
  grpc::ServerBuilder builder;
  builder.AddListeningPort("unix://" + socket_path, grpc::InsecureServerCredentials());
  builder.RegisterService(service_.get());
  server_ = builder.BuildAndStart();
  ::umask(old_umask);
  if (!server_) {
    if (error) *error = "无法在 " + socket_path + " 上启动 gRPC 服务";
    return false;
  }
  // 套接字权限与目录同策略：默认 0600 仅 root；存在 dvweb 组时 0660 放行该组。
  // 这是 WebUI 形态下唯一需要放宽的权限点，且仍不对 other 开放。
  if (web_gid != static_cast<gid_t>(-1) &&
      ::chown(socket_path.c_str(), static_cast<uid_t>(-1), web_gid) == 0) {
    ::chmod(socket_path.c_str(), 0660);
  } else {
    ::chmod(socket_path.c_str(), 0600);  // belt-and-suspenders
  }
  return true;
}

void DvAgentDaemon::Wait() {
  if (server_) {
    server_->Wait();
  }
}

void DvAgentDaemon::Stop() {
  if (server_) {
    server_->Shutdown();
  }
}

}  // namespace daemon_rt
