#include <QCoreApplication>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include "bridge/app_paths.h"
#include "config/cli_config.h"
#include "daemon/dvagent_daemon.h"

namespace {

std::string SocketPath() {
  const char* env = std::getenv("DV_AGENT_SOCKET");
  if (env != nullptr && *env != '\0') {
    return env;
  }
  return "/run/dvagent/dvagent.sock";
}

}  // namespace

int main(int argc, char* argv[]) {
  // CoreLib is built on Qt signals/threads, so a QCoreApplication must exist
  // for the lifetime of the daemon. Data-dir derivation (app_paths) is
  // independent of the application name, so dvagentd and dv share session/db.
  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("dvagentd"));
  QCoreApplication::setOrganizationName(QStringLiteral("yeeztech"));

  // Apply a one-shot --env override (test/prod) just like the CLI does.
  cli_config::SetEnvOverride(QString());
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg.rfind("--env=", 0) == 0) {
      cli_config::SetEnvOverride(QString::fromStdString(arg.substr(6)));
    } else if (arg == "--env" && i + 1 < argc) {
      cli_config::SetEnvOverride(QString::fromStdString(argv[++i]));
    }
  }

  // Block termination signals in all threads, then handle them synchronously in
  // a dedicated thread (gRPC's Server::Shutdown is not async-signal-safe).
  sigset_t sigset;
  sigemptyset(&sigset);
  sigaddset(&sigset, SIGINT);
  sigaddset(&sigset, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &sigset, nullptr);

  daemon_rt::DvAgentDaemon daemon;
  const std::string socket_path = SocketPath();
  std::string error;
  if (!daemon.Start(socket_path, &error)) {
    std::cerr << "dvagentd 启动失败: " << error << std::endl;
    return 1;
  }
  std::cout << "dvagentd 正在监听 unix://" << socket_path << std::endl;

  // Surface the resolved data paths to stderr (-> journald, `journalctl -u dvagent`)
  // so a HOME/env mismatch between dvagentd and the dv CLI is immediately visible
  // instead of silently writing data/logs under the wrong base.
  std::cerr << "dvagentd 数据路径: env=" << cli_config::CurrentEnvId().toStdString()
            << " base=" << app_paths::BaseDir().toStdString()
            << " dataRoot=" << app_paths::DataRoot().toStdString()
            << " coreLog=" << app_paths::CoreLogPath().toStdString() << std::endl;

  std::thread signal_thread([&daemon, &sigset]() {
    int signo = 0;
    sigwait(&sigset, &signo);
    std::cerr << "dvagentd 收到信号 " << signo << "，正在停止..." << std::endl;
    daemon.Stop();
  });

  daemon.Wait();  // blocks until Stop() shuts the gRPC server
  signal_thread.join();
  return 0;
}
