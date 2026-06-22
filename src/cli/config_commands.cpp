#include "config_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/config/actions.h"
#include "command_support.h"
#include "utils/table_printer.h"

namespace config_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeShowCommand());
    registry.Register(MakeUseCommand());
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

  // 环境配置不需要登录，也不初始化 DSCC 用户会话。
  return Registry().Dispatch(cli_support::AppContext::Default(), action, options, PrintHelp);
}

void PrintHelp() {
  std::cout << "环境配置命令 (dv config)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  单个 dv 内置 test/prod 两套环境，数据目录按环境隔离，可同时保持登录。"
            << std::endl;
  std::cout << "  环境选择优先级: --env > DV_ENV 环境变量 > config use 默认 > prod。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv config show" << std::endl;
  std::cout << "  dv config use test" << std::endl;
  std::cout << "  dv config use prod" << std::endl;
  std::cout << "  dv --env test domain list   # 仅本次命令使用 test" << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace config_commands
