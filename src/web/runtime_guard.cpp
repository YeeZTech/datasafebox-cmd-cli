#include "web/runtime_guard.h"

#include "bridge/jwt_claims.h"
#include "web/json_mapper.h"

namespace web {
namespace {

GuardOutcome Fail(int code, const QString& message) {
  GuardOutcome outcome;
  outcome.ok = false;
  outcome.code = code;
  outcome.http_status = HttpStatusForCode(code);
  outcome.message = message;
  return outcome;
}

}  // namespace

GuardOutcome RuntimeGuard::Probe(const cli_support::AppContext& ctx,
                                 bridge::DaemonIdentity* identity_out) {
  QString error;
  const auto identity = ctx.bridge.WhoAmI(&error);
  if (!identity.has_value()) {
    // 守护进程不可达：显式失败，而不是让后续查询返回空列表被误读成"没有数据"。
    return Fail(1, error);
  }
  if (identity_out != nullptr) {
    *identity_out = *identity;
  }
  GuardOutcome outcome;
  outcome.ok = true;
  return outcome;
}

namespace {

// Prepare 与 PrepareForSubscription 的公共部分：两者的身份校验完全一致，只在
// 末尾要不要调 EnsureSession 上分叉（原因见头文件）。
GuardOutcome PrepareImpl(const cli_support::AppContext& ctx,
                         const std::optional<CookieIdentity>& cookie, bool ensure_session) {
  if (!cookie.has_value()) {
    return Fail(3, QStringLiteral("请先登录。"));
  }

  const auto session = bridge::session_store::Load();
  if (!session.has_value() || !session->IsValid()) {
    return Fail(3, QStringLiteral("本地会话已失效，请重新登录。"));
  }

  bridge::DaemonIdentity daemon_identity;
  const GuardOutcome probe = RuntimeGuard::Probe(ctx, &daemon_identity);
  if (!probe.ok) {
    return probe;
  }

  if (daemon_identity.user_id.trimmed().isEmpty()) {
    return Fail(3, QStringLiteral("守护进程尚无登录会话，请重新登录。"));
  }

  // 身份一致性校验：守护进程的会话可能已被另一次登录顶替。此时必须明确报错，
  // 绝不能拿着 A 的 cookie 去执行实际归属 B 的操作。
  if (daemon_identity.user_id.trimmed() != cookie->user_id.trimmed()) {
    return Fail(3, QStringLiteral("当前会话已被其他用户接管，请重新登录。"));
  }
  // 本地 session.json 同样要对得上：它是网关执行业务时实际使用的凭据来源。
  if (session->user_id.trimmed() != cookie->user_id.trimmed()) {
    return Fail(3, QStringLiteral("本地会话与当前登录身份不一致，请重新登录。"));
  }

  // 过期判定放在这里而不是只交给 EnsureSession：订阅路径（PrepareForSubscription）
  // 刻意不调 EnsureSession 以避开守护进程的 op_mutex_，若只靠它，过期会话订阅 SSE
  // 就会静默挂着、永远收不到事件也收不到错误。上面那次 WhoAmI 已经把过期标志带回
  // 来了，直接用，不额外发 RPC。
  if (daemon_identity.expired) {
    return Fail(3, QString::fromUtf8(bridge::kSessionExpiredMessage));
  }

  // 交给守护进程校验并按需惰性启动用户会话；token 过期时返回 code=3。
  if (ensure_session) {
    const bridge::OpResult status = ctx.bridge.EnsureSession();
    if (!status.ok) {
      return Fail(status.code, status.error);
    }
  }

  GuardOutcome outcome;
  outcome.ok = true;
  outcome.session = *session;
  return outcome;
}

}  // namespace

GuardOutcome RuntimeGuard::Prepare(const cli_support::AppContext& ctx,
                                   const std::optional<CookieIdentity>& cookie) {
  return PrepareImpl(ctx, cookie, /*ensure_session=*/true);
}

GuardOutcome RuntimeGuard::PrepareForSubscription(const cli_support::AppContext& ctx,
                                                  const std::optional<CookieIdentity>& cookie) {
  return PrepareImpl(ctx, cookie, /*ensure_session=*/false);
}

}  // namespace web
