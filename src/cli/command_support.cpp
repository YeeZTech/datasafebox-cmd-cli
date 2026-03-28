#include "command_support.h"

#include "utils/table_printer.h"

namespace cli_support {
namespace {

constexpr const char* kLoginRequiredMessage = "请先登录。使用 'dv auth login' 登录。";
constexpr const char* kDatabaseConnectionError = "无法连接到数据库";
constexpr const char* kAccountArrearsMessage = "账号欠费停服，操作受限";

std::string ChooseMeaningfulText(const std::string& value, const std::string& fallback) {
  return HasMeaningfulText(value) ? value : fallback;
}

}  // namespace

CommandRuntime::CommandRuntime()
    : db(Database::GetInstance()), api(api_client::Client::Instance()) {}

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

bool IsNullLiteral(const std::string& value) { return value == "null"; }

bool HasMeaningfulText(const std::string& value) { return !value.empty() && !IsNullLiteral(value); }

std::string DisplayNullableText(const std::string& value) {
  return HasMeaningfulText(value) ? value : "-";
}

std::string ChooseCreator(const std::string& auth_user_id, const std::string& fallback) {
  return ChooseMeaningfulText(auth_user_id, fallback);
}

std::string ChooseApplicant(const std::string& auth_user_id, const std::string& fallback) {
  return ChooseMeaningfulText(auth_user_id, fallback);
}

std::string ResolveDisplayName(Database& db, const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return "-";
  }
  std::string display_name = db.ResolveUserDisplayName(auth_user_id);
  return display_name.empty() ? auth_user_id : display_name;
}

std::string InstanceStatusFromBackend(int status) {
  switch (status) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    case 3:
      return "运行中";
    case 4:
      return "已结束";
    case 5:
      return "已关闭";
    default:
      return "未知";
  }
}

std::string AggregateWhitelistApplyStatus(int aggregated_status) {
  switch (aggregated_status) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    default:
      return "待审核";
  }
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
