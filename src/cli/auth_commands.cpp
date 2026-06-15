#include "auth_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/auth/actions.h"
#include "utils/table_printer.h"

namespace auth_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeLoginCommand());
    registry.Register(MakeLogoutCommand());
    registry.Register(MakeWhoAmICommand());
    return registry;
  }();
  return registry;
}

}  // namespace

int Execute(const std::string& action, const CommandOptions& options) {
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  if (options.help) {
    PrintActionHelp(action);
    return 0;
  }

  return Registry().Dispatch(cli_support::AppContext::Default(), action, options, PrintHelp);
}

bool IsLoggedIn() { return cli_support::IsLoggedIn(); }

std::string GetCurrentUser() { return cli_support::GetCurrentUser(); }

void PrintHelp() {
  std::cout << "用户认证命令 (dv auth)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "登录选项:" << std::endl;
  std::cout << "  无（命令将输出三方登录链接，并要求输入授权码）" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv auth login" << std::endl;
  std::cout << "  dv auth logout" << std::endl;
  std::cout << "  dv auth whoami" << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace auth_commands
