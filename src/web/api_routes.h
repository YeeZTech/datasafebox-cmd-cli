#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_API_ROUTES_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_API_ROUTES_H_

#include "cli/app_context.h"

namespace httplib {
class Server;
}

// 业务 REST 路由：安全域 / 实例 / 审核 / 消息 / 用户。
// 每个端点 = 一次 DsccBridge 调用，与 dv 的「一个子命令 = 一次 RPC」同构。
// 所有端点都先过 RuntimeGuard（登录态 + 守护进程可达 + 身份一致性）。
namespace web {

void RegisterApiRoutes(httplib::Server* server, const cli_support::AppContext& ctx);

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_API_ROUTES_H_
