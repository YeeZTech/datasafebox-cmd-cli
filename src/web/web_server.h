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
  // 非空则启用 OAuth 重定向回调登录；为空时只提供"粘贴授权码"登录。
  // 该地址必须已在 Casdoor 应用配置中注册，否则 Casdoor 会拒绝回调。
  std::string redirect_uri;

  bool TlsEnabled() const { return !tls_cert_file.empty() && !tls_key_file.empty(); }
  // 仅回环地址时可豁免 TLS：此时流量不出本机，信任模型与 dv 经 Unix 域套接字
  // 访问守护进程一致。
  bool IsLoopbackOnly() const;
};

// 从 config.ini（app_paths::ConfigFilePath()）的 [web] 节加载配置，只覆盖文件中
// 出现的字段，其余保留调用方传入的值不变；文件不存在时视为无覆盖，直接返回
// true。调用方应在此之后再解析命令行参数并覆盖同名字段，以保证
// "命令行 > config.ini > 内置默认值" 的优先级。
// 支持的键: listen / port / static_root / tls_cert / tls_key / redirect_uri。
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
