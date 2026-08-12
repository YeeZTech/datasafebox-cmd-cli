#include "web/web_server.h"

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QFileInfo>
#include <QJsonObject>
#include <QSettings>
#include <fstream>
#include <iterator>

#include <httplib.h>

#include "bridge/app_paths.h"
#include "web/api_routes.h"
#include "web/auth_routes.h"
#include "web/json_mapper.h"
#include "web/runtime_guard.h"
#include "web/stream_gate.h"
#include "web/stream_routes.h"
#include "web/web_session.h"

namespace web {
namespace {

// 只有明确的回环地址才算"不出本机"。0.0.0.0/:: 会把服务暴露到所有网卡，
// 必须按可网络访问处理。
bool IsLoopbackAddress(const std::string& address) {
  return address == "127.0.0.1" || address == "::1" || address == "localhost";
}

void SetJsonBody(httplib::Response* res, int http_status, const std::string& body) {
  res->status = http_status;
  res->set_content(body, "application/json; charset=utf-8");
}

void SetGuardFailure(httplib::Response* res, const GuardOutcome& outcome) {
  SetJsonBody(res, outcome.http_status, ErrorBody(outcome.code, outcome.message));
}

// IPv6 字面地址在 URL 里必须加方括号（如 http://[::1]:8080/...），IPv4/域名不用。
std::string FormatHost(const std::string& address) {
  if (address.find(':') != std::string::npos) {
    return "[" + address + "]";
  }
  return address;
}

// 去掉 Host 头里的端口部分，只留主机名。IPv6 字面量形如 "[::1]:8080"，
// 必须从右方括号之后再找冒号，否则会把地址本身的冒号当成端口分隔符。
std::string HostNameOnly(const std::string& host_header) {
  const size_t bracket = host_header.rfind(']');
  const size_t colon = host_header.rfind(':');
  if (colon == std::string::npos) {
    return host_header;
  }
  if (bracket != std::string::npos && colon < bracket) {
    return host_header;  // 形如 "[::1]"，无端口
  }
  return host_header.substr(0, colon);
}

// 允许访问本网关的 Host 名单。
//
// 为什么需要：浏览器不会因为服务只监听 127.0.0.1 就拒绝把别的域名解析到这里。
// 攻击者把 evil.com 的 DNS 指向 127.0.0.1（DNS rebinding），受害者浏览器就会
// 带着 evil.com 的来源去请求本网关。会话 cookie 按域隔离因而不会被携带，
// 认证仍然挡得住；但登录链接、健康检查这类无需认证的端点会被读到，也为后续
// 攻击留了侦察面。按 Host 白名单直接拒掉，成本极低。
bool IsAllowedHost(const std::string& host_header, const ServerConfig& config) {
  if (host_header.empty()) {
    // HTTP/1.1 要求必须带 Host；不带的一律拒绝，避免绕过。
    return false;
  }
  const std::string name = HostNameOnly(host_header);
  if (name == config.listen_address) {
    return true;
  }
  // 回环监听时，浏览器可能用 localhost、127.0.0.1 或 [::1] 中的任意一个。
  if (config.IsLoopbackOnly() &&
      (name == "127.0.0.1" || name == "localhost" || name == "::1" || name == "[::1]")) {
    return true;
  }
  // 显式配置了回调地址（反向代理/自定义域名部署）时，其主机名同样是合法入口。
  if (!config.callback_url.empty()) {
    const size_t scheme_end = config.callback_url.find("://");
    if (scheme_end != std::string::npos) {
      const std::string rest = config.callback_url.substr(scheme_end + 3);
      const std::string authority = rest.substr(0, rest.find('/'));
      if (name == HostNameOnly(authority)) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace

bool ServerConfig::IsLoopbackOnly() const { return IsLoopbackAddress(listen_address); }

bool LoadServerConfigFromFile(ServerConfig* config, QString* error) {
  const QString path = app_paths::ConfigFilePath();
  if (!QFileInfo::exists(path)) {
    return true;
  }

  QSettings settings(path, QSettings::IniFormat);
  settings.beginGroup(QStringLiteral("web"));

  if (settings.contains(QStringLiteral("listen"))) {
    config->listen_address = settings.value(QStringLiteral("listen")).toString().toStdString();
  }
  if (settings.contains(QStringLiteral("port"))) {
    const QString raw = settings.value(QStringLiteral("port")).toString();
    bool ok = false;
    const int port = raw.toInt(&ok);
    if (!ok || port <= 0 || port > 65535) {
      settings.endGroup();
      if (error != nullptr) {
        *error = QStringLiteral("config.ini 中 web/port 非法: %1").arg(raw);
      }
      return false;
    }
    config->port = port;
  }
  if (settings.contains(QStringLiteral("static_root"))) {
    config->static_root = settings.value(QStringLiteral("static_root")).toString().toStdString();
  }
  if (settings.contains(QStringLiteral("tls_cert"))) {
    config->tls_cert_file = settings.value(QStringLiteral("tls_cert")).toString().toStdString();
  }
  if (settings.contains(QStringLiteral("tls_key"))) {
    config->tls_key_file = settings.value(QStringLiteral("tls_key")).toString().toStdString();
  }
  if (settings.contains(QStringLiteral("callback_url"))) {
    config->callback_url = settings.value(QStringLiteral("callback_url")).toString().toStdString();
  }

  settings.endGroup();
  return true;
}

WebServer::WebServer(ServerConfig config) : config_(std::move(config)) {}

WebServer::~WebServer() {
  Stop();
  Wait();
}

bool WebServer::Start(QString* error) {
  const auto fail = [error](const QString& message) {
    if (error != nullptr) {
      *error = message;
    }
    return false;
  };

  // 安全约束：一旦监听非回环地址，会话 cookie 就会走网络传输，明文 HTTP 下等同
  // 于把凭据交给同网段任何人。此处直接拒绝启动，而不是打一条警告了事。
  if (!config_.IsLoopbackOnly() && !config_.TlsEnabled()) {
    return fail(QStringLiteral("拒绝在非回环地址 %1 上以明文 HTTP 启动：请提供 "
                               "--tls-cert/--tls-key，或改为监听 127.0.0.1 并用 SSH "
                               "端口转发访问。")
                    .arg(QString::fromStdString(config_.listen_address)));
  }

  // 登录回调地址：未显式配置时按监听地址推断，仅在回环监听下可靠——非回环
  // 意味着浏览器很可能通过别的主机名/反向代理访问，本机猜不出那个地址。
  if (config_.callback_url.empty()) {
    if (!config_.IsLoopbackOnly()) {
      return fail(
          QStringLiteral("非回环监听地址下必须显式指定 --callback-url"
                         "（浏览器可达的登录回调地址），本机无法自动推断。"));
    }
    const char* scheme = config_.TlsEnabled() ? "https" : "http";
    config_.callback_url = std::string(scheme) + "://" + FormatHost(config_.listen_address) + ":" +
                           std::to_string(config_.port) + "/api/auth/callback";
  }

  if (config_.TlsEnabled()) {
    if (!QFileInfo::exists(QString::fromStdString(config_.tls_cert_file))) {
      return fail(QStringLiteral("TLS 证书不存在: ") +
                  QString::fromStdString(config_.tls_cert_file));
    }
    if (!QFileInfo::exists(QString::fromStdString(config_.tls_key_file))) {
      return fail(QStringLiteral("TLS 私钥不存在: ") +
                  QString::fromStdString(config_.tls_key_file));
    }
    auto ssl_server = std::make_unique<httplib::SSLServer>(config_.tls_cert_file.c_str(),
                                                           config_.tls_key_file.c_str());
    if (!ssl_server->is_valid()) {
      return fail(QStringLiteral("TLS 证书/私钥无法加载，请检查文件格式与匹配关系。"));
    }
    server_ = std::move(ssl_server);
  } else {
    server_ = std::make_unique<httplib::Server>();
  }

  if (!config_.static_root.empty()) {
    if (!server_->set_mount_point("/", config_.static_root)) {
      return fail(QStringLiteral("静态资源目录不可用: ") +
                  QString::fromStdString(config_.static_root));
    }
  }

  // Host 校验必须在路由之前：静态资源与免认证端点也要受它约束。
  server_->set_pre_routing_handler([this](const httplib::Request& req, httplib::Response& res) {
    if (IsAllowedHost(req.get_header_value("Host"), config_)) {
      return httplib::Server::HandlerResponse::Unhandled;
    }
    res.status = 421;  // Misdirected Request
    res.set_content(ErrorBody(1, QStringLiteral("请求的 Host 不被本服务接受。")),
                    "application/json; charset=utf-8");
    return httplib::Server::HandlerResponse::Handled;
  });

  RegisterRoutes();

  // 工作线程数。httplib 是"一个连接占一个线程"，默认只有 max(8, 核数-1)——四核
  // 机器上就是 8 个，而一个实例详情页就要挂两条 SSE 长连接，几个标签页即可把池子
  // 占满，此后新连接只会被 accept 进一个无上限的队列里干等（既不读也不关，对端
  // 关闭后就永久停在 CLOSE_WAIT），表现为整个服务卡死。
  //
  // 这里给足余量，并由 StreamGate::kMaxConcurrentStreams 限制长连接最多占用其中
  // 一部分，保证任何时候都有线程留给普通请求和 /api/healthz 探活。
  // 两个数字要一起调整：池子必须明显大于长连接上限。
  static_assert(StreamGate::kMaxConcurrentStreams < 64,
                "线程池必须给普通请求留出余量，否则长连接可以饿死 /api/healthz");
  // 注意时机：new_task_queue 在 listen 时才被取用，必须在此之前赋值。
  server_->new_task_queue = [] { return new httplib::ThreadPool(64); };

  if (!server_->bind_to_port(config_.listen_address, config_.port)) {
    return fail(QStringLiteral("无法绑定 %1:%2（端口被占用或地址不可用）")
                    .arg(QString::fromStdString(config_.listen_address))
                    .arg(config_.port));
  }

  serve_thread_ = std::thread([this]() { server_->listen_after_bind(); });
  return true;
}

void WebServer::Stop() {
  // 顺序要紧：httplib 的 stop() 会 join 全部工作线程，而挂在 SSE 上的线程正阻塞
  // 在守护进程的流读取里，不会自己醒来。先置关停标志，让它们在下一次心跳（2s 内）
  // 主动收摊，stop() 才不会一直等下去。
  //
  // 这也正是过去"重启 dvweb 最长要等约 90 秒"的成因。
  StreamGate::BeginShutdown();
  if (server_ != nullptr) {
    server_->stop();
  }
}

void WebServer::Wait() {
  if (serve_thread_.joinable()) {
    serve_thread_.join();
  }
}

void WebServer::RegisterRoutes() {
  const cli_support::AppContext ctx = cli_support::AppContext::Default();

  // 存活探测：代理一次 WhoAmI，用于确认"网关 -> 守护进程"这一跳是通的。
  // 不要求浏览器已登录，因此可用于部署后的连通性冒烟。
  server_->Get("/api/healthz", [ctx](const httplib::Request&, httplib::Response& res) {
    bridge::DaemonIdentity identity;
    const GuardOutcome outcome = RuntimeGuard::Probe(ctx, &identity);
    if (!outcome.ok) {
      SetGuardFailure(&res, outcome);
      return;
    }
    QJsonObject body;
    body.insert(QStringLiteral("ok"), true);
    body.insert(QStringLiteral("daemon"), QStringLiteral("reachable"));
    // 守护进程当前身份（未登录时为空），便于排查会话归属问题。
    body.insert(QStringLiteral("daemonUserId"), identity.user_id);
    body.insert(QStringLiteral("daemonUserName"), identity.user_name);
    body.insert(QStringLiteral("loginTime"), identity.login_time);
    SetJsonBody(&res, 200, Dump(body));
  });

  RegisterAuthRoutes(server_.get(), ctx, config_);
  RegisterApiRoutes(server_.get(), ctx);
  RegisterStreamRoutes(server_.get(), ctx);

  // 错误兜底。注意不能挂在 set_file_request_handler 上——那个钩子只在静态文件
  // 命中时触发，未命中的路径根本不会走到，404 会以空响应体返回。
  const std::string static_root = config_.static_root;
  server_->set_error_handler([static_root](const httplib::Request& req, httplib::Response& res) {
    // API 一律回 JSON 错误体，否则前端拿到空响应无从判断失败原因。
    if (req.path.rfind("/api/", 0) == 0) {
      if (res.body.empty()) {
        const bool not_found = res.status == 404;
        res.set_content(ErrorBody(not_found ? 5 : 1, not_found ? QStringLiteral("接口不存在")
                                                               : QStringLiteral("请求处理失败")),
                        "application/json; charset=utf-8");
      }
      return;
    }
    // 单页应用的 history 回退：未知路径交还 index.html 由前端路由接管，
    // 否则直接刷新子路由页（如 /domains/DOM_xxx）会 404。
    if (res.status == 404 && !static_root.empty()) {
      std::ifstream stream(static_root + "/index.html", std::ios::binary);
      if (stream) {
        const std::string html((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
        res.status = 200;
        res.set_content(html, "text/html; charset=utf-8");
      }
    }
  });
}

}  // namespace web
