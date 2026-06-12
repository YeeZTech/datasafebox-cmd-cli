#include <algorithm>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <sstream>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/auth/actions.h"
#include "cli/commands/auth/common.h"
#include "db/database.h"
#include "net/api_client.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace auth_commands {
namespace {

class LogoutCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "logout"; }
  const char* Summary() const override { return "用户登出"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int LogoutCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)options;
  const std::string current_user = cli_support::GetCurrentUser();
  if (current_user.empty()) {
    output::PrintInfo("当前未登录。");
    return 0;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc =
      cli_support::PrepareRuntime(&runtime, cli_support::RuntimeRequirements(false, false));
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  auto user = runtime.db.GetUserByAuthUserId(current_user);
  if (user && !user->token.empty()) {
    runtime.db.UpdateUserTokensByAuthUserId(user->auth_user_id, "", "");
  }

  runtime.db.ClearSession();

  std::cout << std::endl;
  output::PrintSuccess("已退出登录。");

  return 0;
}

void LogoutCommand::PrintHelp() const {
  std::cout << "用户登出 (dv auth logout)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv auth logout" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv auth logout" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeLogoutCommand() {
  return std::make_unique<LogoutCommand>();
}

int Logout(const CommandOptions& options) {
  return LogoutCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace auth_commands
