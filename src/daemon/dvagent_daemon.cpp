#include "daemon/dvagent_daemon.h"

#include <QDir>
#include <QFileInfo>
#include <QString>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bridge/app_paths.h"
#include "config/cli_config.h"

namespace daemon_rt {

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

bool DvAgentDaemon::Start(const std::string& socket_path, std::string* error) {
  socket_path_ = socket_path;

  QString data_error;
  if (!app_paths::EnsureDataRoot(&data_error)) {
    if (error) *error = data_error.toStdString();
    return false;
  }

  // Single-instance: exclusive flock on a lock file beside the socket. The
  // socket directory is restricted to the owner so only same-user/root can
  // reach the socket (the SO_PEERCRED "same user or root" rule from the design).
  const QString socket_dir = QFileInfo(QString::fromStdString(socket_path)).absolutePath();
  if (!QDir().mkpath(socket_dir)) {
    if (error) *error = "无法创建套接字目录: " + socket_dir.toStdString();
    return false;
  }
  ::chmod(socket_dir.toStdString().c_str(), 0700);

  const std::string lock_path = socket_dir.toStdString() + "/dvagentd.lock";
  lock_fd_ = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0600);
  if (lock_fd_ < 0) {
    if (error) *error = "无法打开锁文件 " + lock_path + ": " + std::strerror(errno);
    return false;
  }
  if (::flock(lock_fd_, LOCK_EX | LOCK_NB) != 0) {
    if (error) *error = "另一个 dvagentd 实例已在运行";
    ::close(lock_fd_);
    lock_fd_ = -1;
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

  // Event face: join the kernel netlink "events" group. Best-effort — the
  // daemon still serves RPCs when the kernel module is absent.
  kernel_.SetEventCallback([this](const TrammelEvent& ev) { dispatcher_.OnKernelEvent(ev); });
  std::string kernel_error;
  if (!kernel_.Open(&kernel_error)) {
    std::cerr << "dvagentd: 内核事件通道未连接: " << kernel_error << std::endl;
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
  ::chmod(socket_path.c_str(), 0600);  // belt-and-suspenders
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
