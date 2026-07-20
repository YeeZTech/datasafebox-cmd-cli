#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_AUTH_ROUTES_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_AUTH_ROUTES_H_

#include "cli/app_context.h"
#include "web/web_server.h"

namespace httplib {
class Server;
}

// 登录/登出路由。业务流程与 dv auth login 完全一致（换 token -> 解析账户 ->
// 写 session.json -> Login RPC 交给守护进程），差别只在交互形式：
//   - 默认「粘贴授权码」：与 CLI 相同，浏览器拿到授权链接后回填授权码。零外部依赖。
//   - 可选「重定向回调」：需 redirect_uri 已在 Casdoor 注册，体验更自然。
namespace web {

void RegisterAuthRoutes(httplib::Server* server, const cli_support::AppContext& ctx,
                        const ServerConfig& config);

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_AUTH_ROUTES_H_
