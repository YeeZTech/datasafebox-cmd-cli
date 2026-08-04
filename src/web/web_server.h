#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_WEB_SERVER_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_WEB_SERVER_H_

#include <QString>
#include <memory>
#include <string>
#include <thread>

#include "cli/app_context.h"

// 可视化网关的 HTTP/SSE 服务。它把浏览器请求翻译为一次对 dvagentd 的 gRPC 调用，
// 角色等同于 dv 的命令分发层——区别只是输入来自 HTTP 而非命令行参数。
namespace httplib {
class Server;
}

namespace web {

struct ServerConfig {
  std::string listen_address = "127.0.0.1";
  int port = 8080;
  // 前端构建产物目录；为空则只提供 API（开发期前端可由 Vite dev server 托管）。
  std::string static_root;
  std::string tls_cert_file;
  std::string tls_key_file;
  // 登录成功后 Casdoor 账号中心把授权码转发回来的地址（网关自己的
  // /api/auth/callback）。为空时按 http(s)://<listen>:<port>/api/auth/callback
  // 自动推断（仅回环监听时可推断，非回环必须显式指定）。
  // 注意：这不是 OAuth 的 redirect_uri（那个始终固定为已在 Casdoor 登记过的
  // 账号中心地址，不随部署变化，因而无需在 Casdoor 额外注册），而是塞进
  // state 参数、由账号中心按 state 转发的地址——沿用 dv auth login 现有的
  // "state 转发"机制，见 auth_routes.cpp 的 BuildAuthUrl 注释。
  std::string callback_url;

  bool TlsEnabled() const { return !tls_cert_file.empty() && !tls_key_file.empty(); }
  // 仅回环地址时可豁免 TLS：此时流量不出本机，信任模型与 dv 经 Unix 域套接字
  // 访问守护进程一致。
  bool IsLoopbackOnly() const;
};

// 从 config.ini（app_paths::ConfigFilePath()）的 [web] 节加载配置，只覆盖文件中
// 出现的字段，其余保留调用方传入的值不变；文件不存在时视为无覆盖，直接返回
// true。调用方应在此之后再解析命令行参数并覆盖同名字段，以保证
// "命令行 > config.ini > 内置默认值" 的优先级。
// 支持的键: listen / port / static_root / tls_cert / tls_key / callback_url。
// 仅当文件中的值本身不合法（如 port 非数字）时返回 false 并写 error。
bool LoadServerConfigFromFile(ServerConfig* config, QString* error = nullptr);

class WebServer {
 public:
  explicit WebServer(ServerConfig config);
  ~WebServer();

  WebServer(const WebServer&) = delete;
  WebServer& operator=(const WebServer&) = delete;

  // 校验配置、绑定端口并在后台线程开始服务。绑定失败或安全约束不满足时返回 false。
  bool Start(QString* error = nullptr);
  // 停止服务（可从信号处理线程调用）。
  void Stop();
  // 阻塞直到服务结束。
  void Wait();

 private:
  void RegisterRoutes();

  ServerConfig config_;
  std::unique_ptr<httplib::Server> server_;
  std::thread serve_thread_;
};

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_WEB_SERVER_H_
