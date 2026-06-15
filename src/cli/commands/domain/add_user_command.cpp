#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "utils/table_printer.h"

namespace domain_commands {
namespace {

using cli_support::ToStd;

class AddUserCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "add-user"; }
  const char* Summary() const override { return "添加可见用户"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AddUserCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string user = options.GetOption("u", options.GetOption("user"));

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return cli_support::kUnknownActionErrorCode;
  }
  if (user.empty()) {
    output::PrintError("请提供要添加的用户账号 (-u 或 --user)");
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
  if (!EnsureCreator(runtime, *detail, "添加可见用户")) {
    return cli_support::kPermissionErrorCode;
  }
  if (!EnsureDomainWritable(*detail, "添加可见用户")) {
    return cli_support::kInvalidStateErrorCode;
  }

  dscc::VisibleUserInfo new_user;
  std::string resolve_error;
  if (!ResolveVisibleUserInput(runtime, user, &new_user, &resolve_error)) {
    output::PrintError(resolve_error);
    return cli_support::kGeneralErrorCode;
  }

  for (const dscc::VisibleUserInfo& existing : detail->visible_users) {
    if (existing.auth_user_id == new_user.auth_user_id) {
      output::PrintError("用户 \"" + ToStd(new_user.auth_user_name) + "\" 已在可见用户列表中");
      return cli_support::kInvalidStateErrorCode;
    }
  }
  if (new_user.auth_user_id == detail->creator_user_id) {
    output::PrintError("创建者无需添加为可见用户");
    return cli_support::kInvalidStateErrorCode;
  }

  const bridge::OpResult result =
      runtime.bridge.AddUserToDomain(detail->domain_code, new_user.auth_user_id);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("已将用户 \"" + ToStd(new_user.auth_user_name) + "\" 添加至安全域 \"" +
                       ToStd(detail->domain_name) + "\"。");
  return 0;
}

void AddUserCommand::PrintHelp() const {
  std::cout << "添加可见用户 (dv domain add-user)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain add-user <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -u, --user <账号>  要添加的用户账号 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain add-user \"研发数据域\" -u user1" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeAddUserCommand() {
  return std::make_unique<AddUserCommand>();
}

}  // namespace domain_commands
