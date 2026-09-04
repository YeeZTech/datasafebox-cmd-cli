#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_SESSION_PROTO_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_SESSION_PROTO_H_

#include "bridge/session_store.h"
#include "dvagent.pb.h"

namespace bridge {

// Session <-> LoginRequest 的唯一转换点。
//
// 守护进程收到 LoginRequest 后是用它重建 Session、再覆写 session.json 的，
// 所以这两个方向必须逐字段对称：任何一侧漏一个字段，都等于登录成功的瞬间把它
// 从磁盘上抹掉。owner 就这么丢过一次——它加进 Session 时没同步加进 proto，于是
// 每次 dv auth login 都不肯短路，用户每条命令前都被要求重新登录。转换只写在这
// 一处，客户端与守护进程各自照抄一遍的漂移就没有了。
void SessionToLoginRequest(const Session& session, dvagent::v1::LoginRequest* req);

// login_time 为空时（不带该字段的旧版 dv）回退到当前时间。
Session SessionFromLoginRequest(const dvagent::v1::LoginRequest& req);

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_SESSION_PROTO_H_
