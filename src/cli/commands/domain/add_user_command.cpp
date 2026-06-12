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

class AddUserCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "add-user"; }
  const char* Summary() const override { return "添加可见用户"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AddUserCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string user = options.GetOption("u", options.GetOption("user"));

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }
  if (user.empty()) {
    output::PrintError("请提供要添加的用户账号 (-u 或 --user)");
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
    output::PrintError("只有安全域创建者才能添加可见用户");
    return 4;
  }
  if (!EnsureDomainWritable(*detail, "添加可见用户")) {
    return 7;
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
  }

  // Resolve user input to auth_user_id.
  VisibleUser new_user;
  new_user.domain_code = detail->domain_code;
  std::string resolve_error;
  if (!ResolveVisibleUserInput(db, api, token, user, new_user, resolve_error)) {
    output::PrintError(resolve_error);
    return 1;
  }

  if (HasVisibleUserAuthUserId(detail->visible_users, new_user.auth_user_id)) {
    output::PrintError("用户 \"" + ResolveDisplayName(db, new_user.auth_user_id) +
                       "\" 已在可见用户列表中");
    return 6;
  }

  detail->visible_users.push_back(new_user);

  // Direct API call to /api/domain/update with full visible users
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string update_error;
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
        output::PrintError("调用后端接口失败: 添加可见用户");
      }
      return 1;
    }
  }

  if (!db.UpdateDomain(detail->domain_code, *detail)) {
    output::PrintError("添加用户失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("已将用户 \"" + ResolveDisplayName(db, new_user.auth_user_id) +
                       "\" 添加到安全域 \"" + detail->name + "\" 的可见用户列表。");

  std::cout << std::endl << "当前可见用户: ";
  for (size_t i = 0; i < detail->visible_users.size(); ++i) {
    if (i > 0) {
      std::cout << ", ";
    }
    std::cout << ResolveDisplayName(db, detail->visible_users[i].auth_user_id);
  }
  std::cout << std::endl;

  return 0;
}

void AddUserCommand::PrintHelp() const {
  std::cout << "添加可见用户 (dv domain add-user)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain add-user <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -u, --user <用户账号>  要添加的用户账号 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain add-user \"研发数据域\" -u alice" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeAddUserCommand() {
  return std::make_unique<AddUserCommand>();
}

int AddUser(const CommandOptions& options) {
  return AddUserCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
