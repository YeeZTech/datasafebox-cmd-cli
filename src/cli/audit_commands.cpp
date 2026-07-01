#include "audit_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/audit/actions.h"
#include "command_support.h"
#include "utils/table_printer.h"

namespace audit_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeListCommand());
    registry.Register(MakeInstanceCommand());
    registry.Register(MakeInstanceDetailCommand());
    registry.Register(MakeWhitelistCommand());
    registry.Register(MakeWhitelistDetailCommand());
    registry.Register(MakeExportCommand());
    registry.Register(MakeExportDetailCommand());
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
  std::cout << "  --type <类型>     审核类型: instance/whitelist/export/all (默认: all)"
            << std::endl;
  std::cout << "  --domain <安全域编号> 筛选指定安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "审核选项:" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve/reject (必填)" << std::endl;
  std::cout << "  --reason <原因>  拒绝原因 (可选，仅 reject 时生效)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit list" << std::endl;
  std::cout << "  dv audit instance INS_xxx --action approve" << std::endl;
  std::cout << "  dv audit whitelist APPLY_xxx --action approve" << std::endl;
  std::cout << "  dv audit export APPLY_xxx --file-code FILE_xxx --action approve" << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace audit_commands
