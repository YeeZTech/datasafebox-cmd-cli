#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_AUTH_ROUTES_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_AUTH_ROUTES_H_

#include "cli/app_context.h"
#include "web/web_server.h"

namespace httplib {
class Server;
}

// 登录/登出路由。授权码换会话的业务流程与 dv auth login 完全一致（换 token ->
// 解析账户 -> 写 session.json -> Login RPC 交给守护进程），差别只在授权码怎么
// 拿到手：CLI 让用户手动粘贴，网关则把 state 换成自己的 /api/auth/callback，
// 由 Casdoor 账号中心按现有的 state 转发机制自动送回来，全程不用用户插手。
namespace web {

void RegisterAuthRoutes(httplib::Server* server, const cli_support::AppContext& ctx,
                        const ServerConfig& config);

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_AUTH_ROUTES_H_
