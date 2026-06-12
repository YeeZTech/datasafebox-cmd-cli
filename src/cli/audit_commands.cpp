#include "audit_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "command_support.h"
#include "utils/table_printer.h"

namespace audit_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeListCommand());
    registry.Register(MakeInstanceDetailCommand());
    registry.Register(MakeAuditInstanceCommand());
    registry.Register(MakeWhitelistDetailCommand());
    registry.Register(MakeAuditWhitelistCommand());
    registry.Register(MakeExportDetailCommand());
    registry.Register(MakeAuditExportCommand());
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
  std::cout << "审核管理命令 (dv audit)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  --type <类型>   审核类型: instance/whitelist/export/all (默认)" << std::endl;
  std::cout << "  --domain <安全域> 筛选指定安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "审核选项:" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝)" << std::endl;
  std::cout << "  --file-code <编号> 导出申请详情/审核时指定文件编号" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit list" << std::endl;
  std::cout << "  dv audit list --type instance" << std::endl;
  std::cout << "  dv audit instance-detail inst_12345" << std::endl;
  std::cout << "  dv audit instance inst_12345 --action approve" << std::endl;
  std::cout << "  dv audit whitelist-detail A17736720770637258" << std::endl;
  std::cout << "  dv audit whitelist A17736720770637258 --action approve" << std::endl;
  std::cout << "  dv audit export-detail A17735869339174558 --file-code F17735869339170001"
            << std::endl;
  std::cout << "  dv audit export A17735869339174558 --file-code F17735869339170001 --action reject"
            << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace audit_commands
