#include "command_support.h"

#include "utils/table_printer.h"

namespace cli_support {
namespace {

constexpr const char* kLoginRequiredMessage = "请先登录。使用 'dv auth login' 登录。";

}  // namespace

int PrepareRuntime(CommandRuntime* runtime, const RuntimeOptions& options) {
  if (!runtime) {
    output::PrintError("内部错误: runtime 未初始化");
    return kGeneralErrorCode;
  }

  const auto session = bridge::session_store::Load();
  if (session.has_value()) {
    runtime->session = *session;
  }

  if (options.require_login && !runtime->session.IsValid()) {
    output::PrintError(kLoginRequiredMessage);
    return kLoginRequiredErrorCode;
  }

  if (!options.start_session || !runtime->session.IsValid()) {
    return 0;
  }

  QString error;
  if (!runtime->bridge.InitializeApp(&error)) {
    output::PrintError(ToStd(error));
    return kGeneralErrorCode;
  }
  if (!runtime->bridge.Ready() && !runtime->bridge.StartUserSession(runtime->session, &error)) {
    output::PrintError(ToStd(error));
    return kGeneralErrorCode;
  }

  // Fail fast if the daemon is unreachable so commands return the general error
  // exit code rather than silently empty query results (design: exit 1 also
  // covers "守护进程不可达").
  if (!runtime->bridge.Ping(&error)) {
    output::PrintError(ToStd(error));
    return kGeneralErrorCode;
  }

  if (options.sync_data && !runtime->bridge.SyncData()) {
    output::PrintWarning("数据同步超时，以下结果可能不是最新数据。");
  }

  return 0;
}

int RequireLoggedIn() {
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
