#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_STREAM_ROUTES_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_STREAM_ROUTES_H_

#include "cli/app_context.h"

namespace httplib {
class Server;
}

// 流式端点：内核事件流、实例运行态流，以及导入/导出/加密的进度订阅。
// 全部以 SSE(text/event-stream) 下推——这些场景都是服务端到浏览器的单向流，
// 不需要 WebSocket 的双向能力。
namespace web {

void RegisterStreamRoutes(httplib::Server* server, const cli_support::AppContext& ctx);

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_STREAM_ROUTES_H_
