#include "command_support.h"

#include "bridge/jwt_claims.h"
#include "telemetry/sentry_client.h"
#include "utils/table_printer.h"

namespace cli_support {
namespace {

constexpr const char* kLoginRequiredMessage = "请先登录。使用 'dv auth login' 登录。";

// owner(casdoor 组织)是后加进 Session 的字段——改动前的旧 session.json 没有它，
// 导致 SearchUser 报"会话缺少组织信息"。owner 就在登录 token 的 JWT claims 里，
// 这里就地解析补回并回写，让旧会话在同一条命令内自愈，无需被迫重新登录
// (ResolveAccount 主路径纯本地解析 JWT，过期 token 也能取到 owner)。
void RecoverSessionOwner(CommandRuntime* runtime) {
  if (!runtime->session.owner.trimmed().isEmpty()) {
    return;
  }
  if (runtime->session.access_token.trimmed().isEmpty() || !runtime->casdoor.Enabled()) {
    return;
  }
  const auto account = runtime->casdoor.ResolveAccount(runtime->session.access_token);
  if (!account.ok || account.owner.trimmed().isEmpty()) {
    return;
  }
  runtime->session.owner = account.owner.trimmed();
  bridge::session_store::Save(runtime->session);  // 尽力回写，失败也不影响本次
}

}  // namespace

int PrepareRuntime(CommandRuntime* runtime, const RuntimeOptions& options) {
  if (!runtime) {
    // 调用方传了空指针，这是本程序自己的 bug，不是用户能处理的事——上报。
    output::PrintError("内部错误: runtime 未初始化");
    telemetry::MarkInternalError();
    return kGeneralErrorCode;
  }

  const auto session = bridge::session_store::Load();
  if (session.has_value()) {
    runtime->session = *session;
    RecoverSessionOwner(runtime);
    // 只带 id 与 username：定位到人足够了，邮箱属于额外的 PII，不上报。
    telemetry::SetUser(runtime->session.user_id, runtime->session.user_name);
  }

  if (options.require_login && !runtime->session.IsValid()) {
    output::PrintError(kLoginRequiredMessage);
    return kLoginRequiredErrorCode;
  }

  if (!options.start_session || !runtime->session.IsValid()) {
    return 0;
  }

  // Fail fast if the daemon is unreachable so commands return the general error
  // exit code rather than silently empty query results (design: exit 1 also
  // covers "守护进程不可达").
  QString error;
  if (!runtime->bridge.Ping(&error)) {
    output::PrintError(ToStd(error));
    return kGeneralErrorCode;
  }

  // 让守护进程校验并按需启动用户会话：token 过期/无效（code=3）在执行任何
  // 业务 RPC 之前就报"登录已过期"，而不是各命令各自拿到空结果。
  const bridge::OpResult session_status = runtime->bridge.EnsureSession();
  if (!session_status.ok) {
    output::PrintError(ToStd(session_status.error));
    return ExitCodeForStatus(session_status.code);
  }

  if (options.sync_data && !runtime->bridge.SyncData()) {
    output::PrintWarning("数据同步超时，以下结果可能不是最新数据。");
  }

  return 0;
}

int ExitCodeForStatus(int status_code) {
  switch (status_code) {
    case 3:
      return kLoginRequiredErrorCode;
    case 4:
      return kPermissionErrorCode;
    case 5:
      return kNotFoundErrorCode;
    case 7:
      return kInvalidStateErrorCode;
    default:
      return kGeneralErrorCode;
  }
}

bool CheckQueryStatus(const bridge::OpResult& status, int* rc) {
  if (status.ok) {
    return true;
  }
  output::PrintError(ToStd(status.error));
  if (rc) {
    *rc = ExitCodeForStatus(status.code);
  }
  return false;
}

LoginState CurrentLoginState() {
  const auto session = bridge::session_store::Load();
  if (!session.has_value()) {
    return LoginState::kLoggedOut;
  }
  return bridge::IsJwtExpired(session->access_token) ? LoginState::kExpired : LoginState::kActive;
}

int RequireLoggedIn() {
  // 刻意只判"有没有会话"，不判过期：这是命令组入口的廉价前置闸，真正的登录态
  // 裁决在 PrepareRuntime -> EnsureSession（凡是需要活会话的命令都会走到，并报
  // 统一的过期文案）。在这里连过期一起拦，会顺带拦掉 dv transfer recv ——
  // 纯 P2P 取件不经守护进程、也不需要有效 token，凭房间码即可完成。
  if (IsLoggedIn()) {
    return 0;
  }
  output::PrintError(kLoginRequiredMessage);
  return kLoginRequiredErrorCode;
}

bool IsLoggedIn() { return bridge::session_store::Load().has_value(); }

std::string GetCurrentUser() {
  const auto session = bridge::session_store::Load();
  return session.has_value() ? ToStd(session->user_id) : std::string();
}

std::string ResolveDisplayName(const CommandRuntime& runtime, const QString& auth_user_id) {
  const QString trimmed = auth_user_id.trimmed();
  if (trimmed.isEmpty()) {
    return "-";
  }

  if (trimmed == runtime.session.user_id.trimmed()) {
    const QString name = !runtime.session.user_name.trimmed().isEmpty()
                             ? runtime.session.user_name.trimmed()
                             : runtime.session.display_name.trimmed();
    if (!name.isEmpty()) {
      return ToStd(name);
    }
  }

  const auto info = runtime.bridge.DetailVisibleUser(trimmed);
  if (info.has_value()) {
    QString name = info->auth_user_name.trimmed();
    if (name.isEmpty()) {
      name = info->display_name.trimmed();
    }
    if (name.isEmpty()) {
      name = info->account.trimmed();
    }
    if (!name.isEmpty()) {
      return ToStd(name);
    }
  }
  return ToStd(trimmed);
}

std::optional<dscc::DomainInfo> ResolveDomain(const CommandRuntime& runtime,
                                              const std::string& identifier, int& rc) {
  rc = 0;
  const auto domain = runtime.bridge.FindDomainByIdentifier(ToQ(identifier));
  if (!domain.has_value()) {
    output::PrintError("未找到安全域: " + identifier);
    rc = kNotFoundErrorCode;
  }
  return domain;
}

}  // namespace cli_support
