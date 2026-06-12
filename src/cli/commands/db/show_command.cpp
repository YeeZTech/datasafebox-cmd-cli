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

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "显示指定表的所有数据"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string table = options.GetPositionalArg(0);
  if (table.empty()) {
    output::PrintError("请提供表名。用法: dv db show <tablename>");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::vector<std::string> columns;
  std::vector<std::vector<std::string>> rows;
  if (!db.GetTableData(table, columns, rows)) {
    output::PrintError("表不存在或无法读取: " + table);
    return 1;
  }

  TablePrinter printer;
  printer.SetColorEnabled(!options.no_color);
  printer.SetHeaders(columns);
  for (const auto& row : rows) {
    printer.AddRow(row);
  }

  std::cout << std::endl;
  std::cout << "表 " << table << " 数据 (共 " << rows.size() << " 行)" << std::endl;
  if (options.format == "json") {
    printer.PrintJson();
  } else {
    printer.Print();
  }

  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "显示表数据 (dv db show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv db show <tablename>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv db show domain" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

int Show(const CommandOptions& options) {
  return ShowCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace db_commands
