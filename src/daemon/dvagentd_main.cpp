#include <QCoreApplication>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#include "bridge/app_paths.h"
#include "config/cli_config.h"
#include "daemon/dvagent_daemon.h"
#include "telemetry/sentry_client.h"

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

  // 放在 SIG_BLOCK 之后：sentry-native 的 inproc 后端只接管 SIGSEGV/SIGBUS/
  // SIGILL/SIGFPE/SIGABRT，与这里同步处理的 SIGINT/SIGTERM 不相交，先屏蔽再初始化
  // 可以确保 sentry 自己起的工作线程继承的是已屏蔽的掩码，不会替我们把终止信号收走。
  // 环境解析要读 --env 覆盖，因此也必须晚于上面的 argv 扫描。
  telemetry::Init(QStringLiteral("dvagentd"));

  daemon_rt::DvAgentDaemon daemon;
  const std::string socket_path = SocketPath();
  std::string error;
  bool report_to_sentry = true;
  if (!daemon.Start(socket_path, &error, &report_to_sentry)) {
    std::cerr << "dvagentd 启动失败: " << error << std::endl;
    if (report_to_sentry) {
      // 关键流程点：守护进程内部故障导致起不来时告警。非 root 误启或重复启动
      // （另一个实例已在运行）由 Start() 标为不上报，避免用户误操作噪音。
      telemetry::CaptureError(
          QStringLiteral("dvagentd"),
          QStringLiteral("守护进程启动失败: %1").arg(QString::fromStdString(error)), QVariantMap(),
          QVariantMap(), QStringList{QStringLiteral("dvagentd"), QStringLiteral("start-failure")});
    }
    telemetry::Shutdown();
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
  telemetry::Shutdown();
  return 0;
}
