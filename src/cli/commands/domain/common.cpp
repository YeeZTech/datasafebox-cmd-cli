#include "cli/commands/domain/common.h"

#include <algorithm>
#include <iostream>

#include "bridge/dscc_bridge.h"
#include "utils/table_printer.h"

namespace domain_commands {

using cli_support::ToQ;
using cli_support::ToStd;

bool EnsureDomainWritable(const dscc::DomainInfo& info, const std::string& action_text) {
  if (!bridge::IsDomainInactive(info)) {
    return true;
  }
  output::PrintError("安全域 \"" + ToStd(info.domain_name) + "\" 处于" +
                     ToStd(bridge::DomainStatusText(info)) + "状态，无法" + action_text);
  return false;
}

bool EnsureCreator(const cli_support::CommandRuntime& runtime, const dscc::DomainInfo& info,
                   const std::string& action_text) {
  if (info.creator_user_id.trimmed() == runtime.session.user_id.trimmed()) {
    return true;
  }
  output::PrintError("只有安全域创建者才能" + action_text);
  return false;
}

bool ResolveVisibleUserInput(const cli_support::CommandRuntime& runtime, const std::string& input,
                             dscc::VisibleUserInfo* user, std::string* error) {
  if (error) {
    error->clear();
  }
  if (!user) {
    return false;
  }
  *user = dscc::VisibleUserInfo();

  const QString trimmed = ToQ(input).trimmed();
  if (trimmed.isEmpty()) {
    if (error) {
      *error = "用户标识不能为空";
    }
    return false;
  }

  if (!runtime.backend.Enabled()) {
    if (error) {
      *error = "后端接口未启用，无法解析用户: " + input;
    }
    return false;
  }

  const auto search = runtime.backend.SearchUser(runtime.session.access_token, trimmed);
  if (!search.ok) {
    if (error) {
      *error = "用户搜索失败: " + ToStd(search.error);
    }
    return false;
  }
  if (!search.exist || search.auth_user_id.isEmpty()) {
    if (error) {
      *error = "未找到用户: " + input;
    }
    return false;
  }

  user->account = trimmed;
  user->auth_user_id = search.auth_user_id;
  user->auth_user_name = !search.auth_user_name.isEmpty() ? search.auth_user_name : trimmed;
  user->display_name = !search.display_name.isEmpty() ? search.display_name : user->auth_user_name;
  return true;
}

void PrintEncryptProgressLine(int percent) {
  const int kWidth = 40;
  const int clamped = std::max(0, std::min(100, percent));
  const int filled = (clamped * kWidth) / 100;
  std::string bar(static_cast<size_t>(filled), '#');
  bar += std::string(static_cast<size_t>(kWidth - filled), ' ');
  std::cout << "\r" << bar << " " << clamped << "%" << std::flush;
}

}  // namespace domain_commands
