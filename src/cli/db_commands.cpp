#include "db_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/db/actions.h"
#include "command_support.h"

namespace db_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeShowCommand());
    registry.Register(MakeListTablesCommand());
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

  int login_rc = cli_support::RequireLoggedIn();
  if (login_rc != 0) {
    return login_rc;
  }

  return Registry().Dispatch(cli_support::AppContext::Default(), action, options, PrintHelp);
}

void PrintHelp() {
  std::cout << "数据库调试命令 (dv db)" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  本地域数据库 (domain.db) 由 WCDB 加密，普通工具无法直接读取；" << std::endl;
  std::cout << "  此命令经守护进程复用其已解密的活动连接 dump 原始表，用于排障。" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv db list-tables" << std::endl;
  std::cout << "  dv db show domain" << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace db_commands
