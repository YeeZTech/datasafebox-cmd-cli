#include "instance_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/instance/actions.h"
#include "command_support.h"
#include "utils/table_printer.h"

namespace instance_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeCreateCommand());
    registry.Register(MakeListCommand());
    registry.Register(MakeShowCommand());
    registry.Register(MakeStartCommand());
    registry.Register(MakeDeleteInstanceCommand());
    registry.Register(MakeAddWhitelistCommand());
    registry.Register(MakeRemoveWhitelistCommand());
    registry.Register(MakeImportFileCommand());
    registry.Register(MakeExportFileCommand());
    registry.Register(MakeMonitorCommand());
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
  std::cout << "安全域实例管理命令 (dv instance)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "create 选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  所属安全域 (必填)" << std::endl;
  std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
  std::cout << "  --disk <设备路径>      独立磁盘分区块设备路径 (必填)" << std::endl;
  std::cout << "  --whitelist <路径>     应用白名单主程序路径" << std::endl;
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  筛选指定安全域" << std::endl;
  std::cout << "  --status <状态>        按状态筛选: pending/authorized/running/rejected"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" --disk /dev/sdb1"
            << std::endl;
  std::cout << "  dv instance list" << std::endl;
  std::cout << "  dv instance show \"开发实例1\"" << std::endl;
  std::cout << "  dv instance start \"开发实例1\"" << std::endl;
  std::cout << "  dv instance add-whitelist \"开发实例1\" -p /usr/bin/ls --reason \"调试\""
            << std::endl;
  std::cout << "  dv instance import \"开发实例1\" -f /data/report.pdf.sealed" << std::endl;
  std::cout << "  dv instance export \"开发实例1\" -f \"/mnt/.../report.pdf\" --reason \"项目汇报\""
            << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace instance_commands
