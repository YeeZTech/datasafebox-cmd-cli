#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/auth/actions.h"
#include "utils/table_printer.h"

namespace auth_commands {
namespace {

using cli_support::ToStd;

class WhoAmICommand : public cli_support::Command {
 public:
  const char* Name() const override { return "whoami"; }
  const char* Summary() const override { return "查看当前用户"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int WhoAmICommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)ctx;
  (void)options;
  const auto session = bridge::session_store::Load();
  if (!session.has_value()) {
    output::PrintInfo("当前未登录。请使用 'dv auth login' 登录。");
    return 0;
  }

  const QString display =
      !session->user_name.isEmpty() ? session->user_name : session->display_name;
  std::cout << std::endl;
  std::cout << "认证用户名: " << ToStd(display.isEmpty() ? session->user_id : display) << std::endl;
  std::cout << "认证用户ID: " << ToStd(session->user_id) << std::endl;
  if (!session->owner.isEmpty()) {
    std::cout << "所属组织: " << ToStd(session->owner) << std::endl;
  }
  if (!session->login_time.isEmpty()) {
    std::cout << "登录时间: " << ToStd(session->login_time) << std::endl;
  }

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

}  // namespace auth_commands
