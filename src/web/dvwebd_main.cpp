#include <QCoreApplication>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <thread>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "bridge/app_paths.h"
#include "cli/sdk_facade.h"
#include "config/cli_config.h"
#include "telemetry/sentry_client.h"
#include "web/web_server.h"
#include "web/web_session.h"

namespace {

// 启动时最多等守护进程多久。dvagentd 要先恢复本机运行中的实例（逐个解锁、挂载
// 加密盘，每个 3~5s）才绑定套接字，实例多、开机时网络慢都会拉长这段时间；等不到
// 才退出，交给 systemd 重启。
constexpr int kDaemonWaitSeconds = 300;

// 对守护进程套接字做一次裸 connect()，成功返回 0，否则返回 errno。
int ConnectErrno(const std::string& path) {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) {
    return ENAMETOOLONG;
  }
  std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
  const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return errno;
  }
  const int rc = ::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
  const int err = rc == 0 ? 0 : errno;
  ::close(fd);
  return err;
}

// 等守护进程就绪并取回它的身份（含所在环境）。
//
// 开机与装包时 dvagent、dvweb 是同时被拉起的：dvagent 是 Type=simple，dvweb 的
// After= 只保证它先被 fork，不保证已在监听。此前这里只探测一次、连不上就退出，
// 靠 systemd 每 2s 重启，5 次（约 10s）后触发 StartLimitBurst 永久放弃——有运行中
// 实例的机器每次开机、每次装包网关都起不来。
//
// 等待期间只做裸 connect()，不发 RPC：gRPC 通道连接失败后会进入指数退避（可达分钟
// 级），在它上面轮询的话，守护进程起来了也要等退避到期才重连。连得上再用一个新
// 建的 DsccBridge 发 WhoAmI。
//
// EACCES 也照常等：/run/dvagent 由 systemd 以 root:root 0750 建出，要等 dvagentd
// 启动后把它授予 dvweb 组，网关才进得去；套接字刚绑定的一瞬间也还是 0600。
std::optional<bridge::DaemonIdentity> WaitForDaemon(int timeout_seconds, QString* error) {
  const std::string socket_path = bridge::DaemonSocketPath();
  // 路径超长是配置错误（DV_AGENT_SOCKET 设错了），等多久都不会好，不必空等。
  if (socket_path.size() >= sizeof(sockaddr_un::sun_path)) {
    *error = QString::fromStdString(socket_path + ": " + std::strerror(ENAMETOOLONG));
    return std::nullopt;
  }
  const auto started = std::chrono::steady_clock::now();
  const auto deadline = started + std::chrono::seconds(timeout_seconds);
  bool announced = false;
  while (true) {
    const int err = ConnectErrno(socket_path);
    if (err == 0) {
      bridge::DsccBridge probe;
      const auto identity = probe.WhoAmI(error);
      if (identity.has_value()) {
        if (announced) {
          const auto waited = std::chrono::duration_cast<std::chrono::seconds>(
              std::chrono::steady_clock::now() - started);
          std::cout << "dvwebd 守护进程已就绪（等待 " << waited.count() << " 秒）" << std::endl;
        }
        return identity;
      }
    } else {
      *error = QString::fromStdString(socket_path + ": " + std::strerror(err));
      if (err == EACCES) {
        *error += QStringLiteral(
            "（若持续如此：dvagentd 启动时 dvweb 组可能尚不存在，"
            "请 systemctl restart dvagent）");
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      *error += QStringLiteral("；已等待 %1 秒").arg(timeout_seconds);
      return std::nullopt;
    }
    if (!announced) {
      std::cout << "dvwebd 等待守护进程 dvagentd 就绪（最长 " << timeout_seconds << " 秒）..."
                << std::endl;
      announced = true;
    }
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }
}

void PrintHelp() {
  std::cout << "dvwebd —— 数据安全柜可视化命令行客户端的本机网关\n\n"
            << "用法: dvwebd [选项]\n\n"
            << "选项:\n"
            << "  --listen <地址>      监听地址（默认 127.0.0.1）\n"
            << "  --port <端口>        监听端口（默认 8080）\n"
            << "  --static-root <目录> 前端构建产物目录；省略则只提供 API\n"
            << "  --tls-cert <文件>    TLS 证书（监听非回环地址时必需）\n"
            << "  --tls-key <文件>     TLS 私钥\n"
            << "  --callback-url <URL> 登录回调地址（浏览器可达的 /api/auth/callback）；\n"
            << "                       省略则按 --listen/--port 自动推断，仅回环监听时可推断，\n"
            << "                       监听非回环地址必须显式指定\n"
            << "  --env <test|prod>    覆盖本次运行的环境\n"
            << "  -h, --help           显示本帮助\n\n"
            << "配置文件:\n"
            << "  以上除 --env 外均可写入 config.ini 的 [web] 节（键名去掉前导 --、\n"
            << "  连字符换下划线，如 tls-cert -> tls_cert、callback-url -> callback_url），\n"
            << "  路径与环境选择共用同一个文件（DV_DATA_DIR 下的 config.ini，未设置\n"
            << "  DV_DATA_DIR 时为 ~/.local/share/dv/config.ini）。优先级: 命令行参数 >\n"
            << "  config.ini > 内置默认值。示例:\n"
            << "    [web]\n"
            << "    listen=0.0.0.0\n"
            << "    port=9090\n"
            << "    tls_cert=/etc/dvwebd/cert.pem\n"
            << "    tls_key=/etc/dvwebd/key.pem\n\n"
            << "说明:\n"
            << "  dvwebd 以非 root 身份运行，仅需能连接守护进程的 Unix 域套接字\n"
            << "  （DV_AGENT_SOCKET，默认 /run/dvagent/dvagent.sock）。业务逻辑全部\n"
            << "  由 dvagentd 完成，本进程只做 HTTP/SSE 与 gRPC 之间的翻译。\n";
}

// 参数缺少取值时统一报错，避免静默按默认值启动导致监听在意料之外的地址。
bool NeedValue(int argc, char** argv, int index, const char* name, std::string* out) {
  if (index + 1 >= argc) {
    std::cerr << "参数 " << name << " 缺少取值" << std::endl;
    return false;
  }
  *out = argv[index + 1];
  return true;
}

}  // namespace

int main(int argc, char* argv[]) {
  // 与 dvagentd 一致：Bridge 层的 Qt 网络客户端（BackendClient/CasdoorClient）依赖
  // Qt 事件循环，故整个进程生命周期内必须存在 QCoreApplication。
  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("dvwebd"));
  QCoreApplication::setOrganizationName(QStringLiteral("yeeztech"));

  web::ServerConfig config;
  std::string env_override;

  // 先用 config.ini 的 [web] 节覆盖内置默认值，命令行参数随后在下面的循环里
  // 再覆盖一遍，从而得到 "命令行 > config.ini > 内置默认值" 的优先级。
  {
    QString config_error;
    if (!web::LoadServerConfigFromFile(&config, &config_error)) {
      std::cerr << "dvwebd 启动失败: " << config_error.toStdString() << std::endl;
      return 2;
    }
  }

  cli_config::SetEnvOverride(QString());
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    std::string value;
    if (arg == "-h" || arg == "--help") {
      PrintHelp();
      return 0;
    } else if (arg == "--listen") {
      if (!NeedValue(argc, argv, i, "--listen", &config.listen_address)) return 2;
      ++i;
    } else if (arg == "--port") {
      if (!NeedValue(argc, argv, i, "--port", &value)) return 2;
      config.port = std::atoi(value.c_str());
      if (config.port <= 0 || config.port > 65535) {
        std::cerr << "端口非法: " << value << std::endl;
        return 2;
      }
      ++i;
    } else if (arg == "--static-root") {
      if (!NeedValue(argc, argv, i, "--static-root", &config.static_root)) return 2;
      ++i;
    } else if (arg == "--tls-cert") {
      if (!NeedValue(argc, argv, i, "--tls-cert", &config.tls_cert_file)) return 2;
      ++i;
    } else if (arg == "--tls-key") {
      if (!NeedValue(argc, argv, i, "--tls-key", &config.tls_key_file)) return 2;
      ++i;
    } else if (arg == "--callback-url") {
      if (!NeedValue(argc, argv, i, "--callback-url", &config.callback_url)) return 2;
      ++i;
    } else if (arg.rfind("--env=", 0) == 0) {
      env_override = arg.substr(6);
    } else if (arg == "--env") {
      if (!NeedValue(argc, argv, i, "--env", &env_override)) return 2;
      ++i;
    } else {
      std::cerr << "未知参数: " << arg << "（用 --help 查看用法）" << std::endl;
      return 2;
    }
  }
  // 环境必须在这里定下来：后面 cookie 密钥的落盘路径（数据根按环境隔离）与
  // Casdoor/后端端点（AppContext 的静态实例首次构造时冻结）都依赖它。
  if (!env_override.empty()) {
    // 显式 --env 优先，便于排障时强制指定。
    cli_config::SetEnvOverride(QString::fromStdString(env_override));
  } else {
    // dvwebd 有独立数据根，因而有独立的 config.ini；若各自解析环境，就可能出现
    // 网关按 prod 拼登录端点、而守护进程实际跑在 test 的分叉。这里以守护进程为准。
    QString probe_error;
    const auto identity = WaitForDaemon(kDaemonWaitSeconds, &probe_error);
    if (!identity.has_value()) {
      // 等满仍不可达就不猜环境：此时网关也做不了任何业务，直接失败更好排查。
      std::cerr << "dvwebd 启动失败: 无法连接守护进程(" << probe_error.toStdString()
                << ")。请确认 dvagent 服务已启动，或用 --env 显式指定环境以跳过探测。" << std::endl;
      return 1;
    }
    if (identity->env.trimmed().isEmpty()) {
      // 可达但没报告环境 = 守护进程版本早于本特性。必须与"不可达"区分开，否则
      // 滚动升级（新 dvwebd + 旧 dvagentd）时只会看到一条空括号的错误，无从下手。
      std::cerr << "dvwebd 启动失败: 守护进程版本过旧，未报告当前环境。"
                << "请先升级并重启 dvagentd（WebUI 也需要其套接字分组授权），"
                << "或用 --env <test|prod> 显式指定以先行启动。" << std::endl;
      return 1;
    }
    cli_config::SetEnvOverride(identity->env.trimmed());
    std::cout << "dvwebd 跟随守护进程环境: " << identity->env.trimmed().toStdString() << std::endl;
  }

  // cookie 签名密钥必须在开始服务前就绪，否则无法签发/校验任何会话。
  QString error;
  if (!web::SessionSigner::Init(&error)) {
    std::cerr << "dvwebd 启动失败: " << error.toStdString() << std::endl;
    return 1;
  }

  // 与 dvagentd 相同的信号处理方式：先在所有线程屏蔽，再由专用线程同步处理，
  // 避免在信号上下文里调用非异步信号安全的停止逻辑。
  sigset_t sigset;
  sigemptyset(&sigset);
  sigaddset(&sigset, SIGINT);
  sigaddset(&sigset, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &sigset, nullptr);

  // 必须晚于上面的环境解析：Sentry 缓存目录按环境隔离的数据根来定，而本单元
  // 的 ProtectSystem=strict 只放行了 /var/lib/dvweb（见 packaging/dvweb.service）。
  telemetry::Init(QStringLiteral("dvwebd"));

  web::WebServer server(config);
  if (!server.Start(&error)) {
    std::cerr << "dvwebd 启动失败: " << error.toStdString() << std::endl;
    // 同 dvagentd：关键流程点，保留告警。固定 fingerprint 尤其重要——端口被占用时
    // Restart=on-failure 每 2 秒重启一次，曾经攒出 77 条同一故障的事件。
    telemetry::CaptureError(QStringLiteral("dvwebd"), QStringLiteral("网关启动失败: %1").arg(error),
                            QVariantMap(), QVariantMap(),
                            QStringList{QStringLiteral("dvwebd"), QStringLiteral("start-failure")});
    telemetry::Shutdown();
    return 1;
  }

  const char* scheme = config.TlsEnabled() ? "https" : "http";
  std::cout << "dvwebd 正在监听 " << scheme << "://" << config.listen_address << ":" << config.port
            << std::endl;
  if (config.IsLoopbackOnly()) {
    std::cout << "（仅本机可访问；远程使用请通过 SSH 端口转发）" << std::endl;
  }

  // 与 dvagentd 一样把解析出的数据路径打到 stderr(-> journald)，便于排查
  // HOME/env 不一致导致网关与守护进程读到不同 session.json 的问题。
  std::cerr << "dvwebd 数据路径: env=" << cli_config::CurrentEnvId().toStdString()
            << " base=" << app_paths::BaseDir().toStdString()
            << " dataRoot=" << app_paths::DataRoot().toStdString() << std::endl;

  std::thread signal_thread([&server, &sigset]() {
    int signo = 0;
    sigwait(&sigset, &signo);
    std::cerr << "dvwebd 收到信号 " << signo << "，正在停止..." << std::endl;
    server.Stop();
  });

  server.Wait();
  signal_thread.join();
  telemetry::Shutdown();
  return 0;
}
