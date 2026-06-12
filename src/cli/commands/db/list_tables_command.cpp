#include <iostream>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/db/actions.h"
#include "cli/commands/db/common.h"
#include "cli/db_commands.h"
#include "db/database.h"
#include "utils/table_printer.h"

namespace db_commands {
namespace {

class ListTablesCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list-tables"; }
  const char* Summary() const override { return "列出所有表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListTablesCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::vector<std::string> tables;
  if (!db.ListTables(tables)) {
    output::PrintError("无法读取表列表");
    return 1;
  }

  TablePrinter printer;
  printer.SetColorEnabled(!options.no_color);
  printer.SetHeaders({"table"});
  for (const auto& t : tables) {
    printer.AddRow({t});
  }

  std::cout << std::endl;
  std::cout << "数据库表列表 (共 " << tables.size() << " 张)" << std::endl;
  if (options.format == "json") {
    printer.PrintJson();
  } else {
    printer.Print();
  }

  return 0;
}

void ListTablesCommand::PrintHelp() const {
  std::cout << "列出所有表 (dv db list-tables)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv db list-tables" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv db list-tables" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListTablesCommand() {
  return std::make_unique<ListTablesCommand>();
}

int ListTables(const CommandOptions& options) {
  return ListTablesCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace db_commands
