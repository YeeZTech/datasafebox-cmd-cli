#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/auth/actions.h"
#include "telemetry/sentry_client.h"
#include "utils/table_printer.h"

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
  const auto session = bridge::session_store::Load();
  if (!session.has_value()) {
    output::PrintInfo("当前未登录。");
    return 0;
  }

  // Drop the daemon's in-memory session (best-effort; the local clear below is
  // authoritative for the login gate).
  ctx.bridge.Logout();

  if (!bridge::session_store::Clear()) {
    output::PrintError("清除登录会话失败");
    return cli_support::kGeneralErrorCode;
  }
  // 会话已清掉，后续事件不应再挂在这个用户身上（PrepareRuntime 在本次进程里
  // 已经 SetUser 过了）。
  telemetry::ClearUser();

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

}  // namespace auth_commands
