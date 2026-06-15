#include "instance_commands.h"

#include <iostream>
#include <string>

#include "command_support.h"
#include "utils/table_printer.h"

namespace instance_commands {

int Execute(const std::string& action, const CommandOptions& options) {
  (void)options;
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  output::PrintError("实例管理功能正在迁移至 DSCC-SDK 架构，当前版本暂不可用。");
  output::PrintInfo("安全域/审核/消息功能不受影响，可正常使用。");
  return cli_support::kGeneralErrorCode;
}

void PrintHelp() {
  std::cout << "安全域实例管理命令 (dv instance)" << std::endl;
  std::cout << std::endl;
  std::cout << "实例管理功能正在迁移至 DSCC-SDK 架构，当前版本暂不可用。" << std::endl;
  std::cout << "如需查看实例化申请，请使用 'dv audit list --type instance'。" << std::endl;
}

void PrintActionHelp(const std::string& action) {
  (void)action;
  PrintHelp();
}

}  // namespace instance_commands
