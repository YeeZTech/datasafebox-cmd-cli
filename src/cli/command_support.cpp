#include "command_support.h"

#include "utils/table_printer.h"

namespace cli_support {
namespace {

constexpr const char* kLoginRequiredMessage = "请先登录。使用 'dv auth login' 登录。";
constexpr const char* kDatabaseConnectionError = "无法连接到数据库";
constexpr const char* kAccountArrearsMessage = "账号欠费停服，操作受限";

}  // namespace

CommandRuntime::CommandRuntime(const AppContext& ctx) : db(ctx.db), api(ctx.api) {}

int PrepareRuntime(CommandRuntime* runtime, const RuntimeRequirements& requirements) {
  if (!runtime) {
    output::PrintError(kDatabaseConnectionError);
    return kDatabaseErrorCode;
  }

  runtime->current_user = runtime->db.LoadSession();
  runtime->current_user_info.reset();
  runtime->token.clear();

  if (requirements.require_login && runtime->current_user.empty()) {
    output::PrintError(kLoginRequiredMessage);
    return kLoginRequiredErrorCode;
  }

  if (!runtime->db.Open()) {
    output::PrintError(kDatabaseConnectionError);
    return kDatabaseErrorCode;
  }

  if (!runtime->current_user.empty()) {
    runtime->current_user_info = runtime->db.GetUserByAuthUserId(runtime->current_user);
    if (runtime->current_user_info) {
      runtime->token = runtime->current_user_info->token;
    }
  }

  if (requirements.require_token && runtime->token.empty()) {
    output::PrintError(requirements.missing_token_error);
    return kDatabaseErrorCode;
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

bool IsLoggedIn() { return !Database::GetInstance().LoadSession().empty(); }

std::string GetCurrentUser() { return Database::GetInstance().LoadSession(); }

std::string ResolveDisplayName(Database& db, const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return "-";
  }
  std::string display_name = db.ResolveUserDisplayName(auth_user_id);
  return display_name.empty() ? auth_user_id : display_name;
}

std::unique_ptr<Domain> ResolveDomain(Database& db, const std::string& identifier, int& rc) {
  rc = 0;
  std::string error;
  auto domain = db.FindDomainByIdentifier(identifier, &error);
  if (domain) {
    return domain;
  }

  if (!error.empty()) {
    output::PrintError(error);
    rc = 7;
  } else {
    output::PrintError("未找到安全域: " + identifier);
    rc = 5;
  }
  return nullptr;
}

bool PrintAccountArrearsBlock(const api_client::Client::BackendResultMeta& backend_result) {
  if (!backend_result.IsAccountArrearsBlock()) {
    return false;
  }
  output::PrintError(backend_result.result_desc.empty() ? kAccountArrearsMessage
                                                        : backend_result.result_desc);
  return true;
}

}  // namespace cli_support
