#include "domain_commands.h"

#include <iostream>
#include <string>

#include "cli/command.h"
#include "cli/commands/domain/actions.h"
#include "command_support.h"
#include "utils/table_printer.h"

namespace domain_commands {

namespace {

cli_support::CommandRegistry& Registry() {
  static cli_support::CommandRegistry registry = [] {
    cli_support::CommandRegistry registry;
    registry.Register(MakeCreateCommand());
    registry.Register(MakeListCommand());
    registry.Register(MakeShowCommand());
    registry.Register(MakeUpdateCommand());
    registry.Register(MakeCloseCommand());
    registry.Register(MakeDeleteCommand());
    registry.Register(MakeArchiveCommand());
    registry.Register(MakeUnarchiveCommand());
    registry.Register(MakeAddUserCommand());
    registry.Register(MakeRemoveUserCommand());
    registry.Register(MakeEncryptCommand());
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
  std::cout << "安全域管理命令 (dv domain)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  Registry().PrintActionList();
  std::cout << std::endl;
  std::cout << "create 选项:" << std::endl;
  std::cout << "  -n, --name <名称>    安全域名称 (2~32字符，仅支持中文、英文、数字、_、-，必填)"
            << std::endl;
  std::cout << "  --payer <承担方>     费用承担方: 创建者/使用者 (必填)" << std::endl;
  std::cout << "  --desc <描述>        安全域描述 (可选，最多500字符)" << std::endl;
  std::cout << "  --users <用户列表>   可见用户，逗号分隔" << std::endl;
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  --status <状态>  按状态筛选: running/closed" << std::endl;
  std::cout << "  --archived       查看已归档的安全域" << std::endl;
  std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
  std::cout << std::endl;
  std::cout << "show 选项:" << std::endl;
  std::cout << "  --section <部分>  显示部分: info/users/instances/whitelist/exports/all"
            << std::endl;
  std::cout << std::endl;
  std::cout << "update 选项:" << std::endl;
  std::cout << "  --desc <描述>        安全域描述 (必填，最多500字符)" << std::endl;
  std::cout << "  --description <描述> --desc 的别名" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain create -n \"研发数据域\" --payer 创建者 --desc "
               "\"研发敏感数据\""
            << std::endl;
  std::cout << "  dv domain list" << std::endl;
  std::cout << "  dv domain show \"研发数据域\"" << std::endl;
  std::cout << "  dv domain update \"研发数据域\" --desc \"新的描述\"" << std::endl;
  std::cout << "  dv domain archive \"研发数据域\"" << std::endl;
  std::cout << "  dv domain add-user \"研发数据域\" -u user1" << std::endl;
  std::cout << "  dv domain encrypt \"研发数据域\" -f /path/to/file.docx" << std::endl;
}

void PrintActionHelp(const std::string& action) { Registry().PrintActionHelp(action, PrintHelp); }

}  // namespace domain_commands
