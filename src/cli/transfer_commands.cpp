#include "transfer_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/transfer/actions.h"
#include "command_support.h"
#include "utils/table_printer.h"

namespace transfer_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeReceiveCommand());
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

  // 取件本身不查安全域数据，但 --import 要落到实例上，且取件码属于账号间的
  // 定向投递，因此整组统一要求已登录。
  int login_rc = cli_support::RequireLoggedIn();
  if (login_rc != 0) {
    return login_rc;
  }

  return Registry().Dispatch(cli_support::AppContext::Default(), action, options, PrintHelp);
}

void PrintHelp() {
  std::cout << "加密文件传输命令 (dv transfer)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  数据安全柜控制台把文件加密到安全域后会生成 6 位取件码；在本机凭码取回，"
            << std::endl;
  std::cout << "  文件经 WebRTC 点对点直传，内容不经过服务器。取件码 1 小时内有效，只能用一次。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv transfer recv A1B2C3" << std::endl;
  std::cout << "  dv transfer recv A1B2C3 -o /data/inbox" << std::endl;
  std::cout << "  dv transfer recv A1B2C3 --import INS_xxx   # 取回后直接导入实例" << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace transfer_commands
