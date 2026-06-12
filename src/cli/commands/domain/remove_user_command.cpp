#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "cli/domain_commands.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::ChooseCreator;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::PayerFromPayType;

namespace domain_commands {
namespace {

class RemoveUserCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "remove-user"; }
  const char* Summary() const override { return "移除可见用户"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int RemoveUserCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string user = options.GetOption("u", options.GetOption("user"));

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }
  if (user.empty()) {
    output::PrintError("请提供要移除的用户账号 (-u 或 --user)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  // Check permission
  std::string current_user = auth_commands::GetCurrentUser();
  if (detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能移除可见用户");
    return 4;
  }
  if (!EnsureDomainWritable(*detail, "移除可见用户")) {
    return 7;
  }

  std::string remove_auth_user_id;
  for (const auto& visible_user : detail->visible_users) {
    if (visible_user.auth_user_id == user) {
      remove_auth_user_id = visible_user.auth_user_id;
      break;
    }
  }

  if (remove_auth_user_id.empty()) {
    std::set<std::string> matched_auth_user_ids;
    for (const auto& local_user : db.FindUsersByName(user)) {
      if (!local_user.auth_user_id.empty() &&
          HasVisibleUserAuthUserId(detail->visible_users, local_user.auth_user_id)) {
        matched_auth_user_ids.insert(local_user.auth_user_id);
      }
    }

    if (matched_auth_user_ids.size() == 1) {
      remove_auth_user_id = *matched_auth_user_ids.begin();
    } else if (matched_auth_user_ids.size() > 1) {
      output::PrintError("存在多个同名可见用户，请改用 auth_user_id 删除");
      return 7;
    }
  }

  if (remove_auth_user_id.empty()) {
    output::PrintError("用户 \"" + user + "\" 不在可见用户列表中");
    return 5;
  }

  detail->visible_users.erase(
      std::remove_if(detail->visible_users.begin(), detail->visible_users.end(),
                     [&remove_auth_user_id](const VisibleUser& visible_user) {
                       return visible_user.auth_user_id == remove_auth_user_id;
                     }),
      detail->visible_users.end());

  // Direct API call to /api/domain/update with full visible users
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string update_error;
    std::string token;
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/domain/update");
      return 1;
    }
    if (domain_code.empty()) {
      output::PrintError("domainCode为空，无法调用 /api/domain/update");
      return 1;
    }
    if (!api.UpdateDomainVisibleUsers(token, domain_code, detail->visible_users, &backend_result,
                                      &update_error)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      if (!update_error.empty()) {
        output::PrintError(update_error);
      } else {
        output::PrintError("调用后端接口失败: 移除可见用户");
      }
      return 1;
    }
  }

  if (!db.UpdateDomain(detail->domain_code, *detail)) {
    output::PrintError("移除用户失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("已将用户 \"" + ResolveDisplayName(db, remove_auth_user_id) +
                       "\" 从安全域 \"" + detail->name + "\" 的可见用户列表中移除。");

  std::cout << std::endl << "当前可见用户: ";
  if (detail->visible_users.empty()) {
    std::cout << "(无)";
  } else {
    for (size_t i = 0; i < detail->visible_users.size(); ++i) {
      if (i > 0) {
        std::cout << ", ";
      }
      std::cout << ResolveDisplayName(db, detail->visible_users[i].auth_user_id);
    }
  }
  std::cout << std::endl;

  return 0;
}

void RemoveUserCommand::PrintHelp() const {
  std::cout << "移除可见用户 (dv domain remove-user)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain remove-user <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -u, --user <用户账号>  要移除的用户账号 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain remove-user \"研发数据域\" -u alice" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeRemoveUserCommand() {
  return std::make_unique<RemoveUserCommand>();
}

int RemoveUser(const CommandOptions& options) {
  return RemoveUserCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
