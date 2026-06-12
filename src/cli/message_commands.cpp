#include "message_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/message/actions.h"
#include "cli/commands/message/common.h"
#include "command_support.h"
#include "utils/table_printer.h"

namespace message_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeListCommand());
    registry.Register(MakeShowCommand());
    registry.Register(MakeReadCommand());
    registry.Register(MakeReadAllCommand());
    registry.Register(MakeDeleteMessageCommand());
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
  std::cout << "消息中心命令 (dv message)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  --filter <条件>  过滤: all (默认) / unread" << std::endl;
  std::cout << "  --page <页码>    页码，默认为 1" << std::endl;
  std::cout << "  --size <数量>    每页数量，默认为 10" << std::endl;
  std::cout << std::endl;
  std::cout << "delete 选项:" << std::endl;
  std::cout << "  --force  跳过确认" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message list" << std::endl;
  std::cout << "  dv message list --filter unread" << std::endl;
  std::cout << "  dv message show msg_001" << std::endl;
  std::cout << "  dv message read msg_001" << std::endl;
  std::cout << "  dv message read-all" << std::endl;
  std::cout << "  dv message delete msg_001" << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace message_commands
