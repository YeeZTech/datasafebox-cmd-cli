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

class WhoAmICommand : public cli_support::Command {
 public:
  const char* Name() const override { return "whoami"; }
  const char* Summary() const override { return "查看当前用户"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int WhoAmICommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)options;
  const std::string current_user = cli_support::GetCurrentUser();
  if (current_user.empty()) {
    output::PrintInfo("当前未登录。请使用 'dv auth login' 登录。");
    return 0;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc =
      cli_support::PrepareRuntime(&runtime, cli_support::RuntimeRequirements(false, false));
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  auto user = runtime.db.GetUserByAuthUserId(current_user);
  std::string auth_user_name =
      (user && !user->auth_user_name.empty()) ? user->auth_user_name : current_user;

  std::cout << std::endl;
  std::cout << "认证用户名: " << auth_user_name << std::endl;
  std::cout << "认证用户ID: " << current_user << std::endl;
  std::cout << "登录时间: " << utils::GetCurrentTimestamp() << std::endl;

  return 0;
}

void WhoAmICommand::PrintHelp() const {
  std::cout << "查看当前用户 (dv auth whoami)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv auth whoami" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv auth whoami" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeWhoAmICommand() {
  return std::make_unique<WhoAmICommand>();
}

int WhoAmI(const CommandOptions& options) {
  return WhoAmICommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace auth_commands
