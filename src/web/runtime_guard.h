#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_RUNTIME_GUARD_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_RUNTIME_GUARD_H_

#include <QString>
#include <optional>

#include "bridge/session_store.h"
#include "cli/app_context.h"
#include "web/web_session.h"

// 业务请求的统一前置校验，对应 dv 命令层的 cli_support::PrepareRuntime。
//
// 与 CLI 的差异：
//   1. 多一步**身份一致性校验**。守护进程是单一全局会话，任何一次 Login（包括
//      另一个终端执行 dv auth login）都会顶替它的当前身份。若不校验，A 的浏览器
//      会在毫不知情的情况下以 B 的身份读写数据。
//   2. 不调用 SyncData。瘦客户端的 SyncData 本就是 no-op（见 sdk_facade.cpp），
//      真正的周期同步由守护进程的 CoreDaemon 承担，网关无需逐请求触发。
namespace web {

struct GuardOutcome {
  bool ok = false;
  int http_status = 200;
  // 与 StatusReply.code 同语义（0 成功；1 一般错误；3 未登录/已过期 ...），
  // 供前端按码分支处理。
  int code = 0;
  QString message;
  bridge::Session session;  // ok 为真时有效
};

class RuntimeGuard {
 public:
  // 需要登录的请求的前置。cookie 为空或失效即 401。
  static GuardOutcome Prepare(const cli_support::AppContext& ctx,
                              const std::optional<CookieIdentity>& cookie);

  // 进度订阅端点专用的前置：做完整的身份校验，但**不调用 EnsureSession**。
  //
  // EnsureSession 在守护进程侧要抢 op_mutex_，而那把锁正被它要观察的那个长任务
  // （加密/导入，整个过程都持锁）占着——订阅一个作业的进度反而会被这个作业自己
  // 挡住，卡到 kSyncTimeoutMs 超时，于是端点返回 HTTP 错误而不是事件流，浏览器
  // 侧只看到 EventSource onerror，永远等不到 done 帧。
  //
  // 去掉这一步是安全的：EnsureSession 的职责是"业务操作前惰性拉起 CoreLib 用户
  // 会话"，而进度订阅不执行任何业务操作，只读网关自己内存里的作业状态；作业本身
  // 在创建时（POST /api/encrypt 等）已经过完整的 Prepare 校验。
  static GuardOutcome PrepareForSubscription(const cli_support::AppContext& ctx,
                                             const std::optional<CookieIdentity>& cookie);

  // 仅探测守护进程可达性与其当前身份，不要求浏览器已登录（/healthz 用）。
  static GuardOutcome Probe(const cli_support::AppContext& ctx,
                            bridge::DaemonIdentity* identity_out = nullptr);
};

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_RUNTIME_GUARD_H_
