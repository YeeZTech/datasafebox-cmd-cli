#include <iostream>
#include <memory>
#include <vector>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "utils/table_printer.h"

namespace domain_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

class RemoveUserCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "remove-user"; }
  const char* Summary() const override { return "移除可见用户"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int RemoveUserCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string user = options.GetOption("u", options.GetOption("user"));

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return cli_support::kUnknownActionErrorCode;
  }
  if (user.empty()) {
    output::PrintError("请提供要移除的用户账号 (-u 或 --user)");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto detail = cli_support::ResolveDomain(runtime, identifier, rc);
  if (!detail.has_value()) {
    return rc;
  }
  if (!EnsureCreator(runtime, *detail, "移除可见用户")) {
    return cli_support::kPermissionErrorCode;
  }
  if (!EnsureDomainWritable(*detail, "移除可见用户")) {
    return cli_support::kInvalidStateErrorCode;
  }

  // 输入可以是 auth_user_id、账号或认证用户名；同名多人时要求改用 auth_user_id。
  const QString needle = ToQ(user).trimmed();
  std::vector<dscc::VisibleUserInfo> matches;
  for (const dscc::VisibleUserInfo& visible_user : detail->visible_users) {
    if (visible_user.auth_user_id == needle) {
      matches.assign(1, visible_user);
      break;
    }
    if (visible_user.account == needle || visible_user.auth_user_name == needle ||
        visible_user.display_name == needle) {
      matches.push_back(visible_user);
    }
  }

  if (matches.empty()) {
    output::PrintError("用户 \"" + user + "\" 不在可见用户列表中");
    return cli_support::kNotFoundErrorCode;
  }
  if (matches.size() > 1) {
    output::PrintError("存在多个同名可见用户，请改用 auth_user_id 删除");
    return cli_support::kInvalidStateErrorCode;
  }

  const dscc::VisibleUserInfo target = matches.front();
  const bridge::OpResult result =
      runtime.bridge.RemoveUserFromDomain(detail->domain_code, target.auth_user_id);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  const QString display =
      !target.auth_user_name.isEmpty() ? target.auth_user_name : target.auth_user_id;
  output::PrintSuccess("已将用户 \"" + ToStd(display) + "\" 从安全域 \"" +
                       ToStd(detail->domain_name) + "\" 移除。");
  return 0;
}

void RemoveUserCommand::PrintHelp() const {
  std::cout << "移除可见用户 (dv domain remove-user)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain remove-user <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -u, --user <账号>  要移除的用户账号或 auth_user_id (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain remove-user \"研发数据域\" -u user1" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeRemoveUserCommand() {
  return std::make_unique<RemoveUserCommand>();
}

}  // namespace domain_commands
