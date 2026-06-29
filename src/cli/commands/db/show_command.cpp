#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/db/actions.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace db_commands {
namespace {

using cli_support::ToStd;

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "显示指定表的所有数据"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string table = options.GetPositionalArg(0);
  if (table.empty()) {
    output::PrintError("请提供表名。用法: dv db show <tablename>");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const std::optional<bridge::DbTableContent> content =
      runtime.bridge.ShowDbTable(cli_support::ToQ(table));
  if (!content.has_value()) {
    output::PrintError("表不存在或无法读取: " + table);
    return cli_support::kNotFoundErrorCode;
  }

  TablePrinter printer;
  std::vector<std::string> headers;
  headers.reserve(content->columns.size());
  for (const QString& column : content->columns) {
    headers.push_back(ToStd(column));
  }
  printer.SetHeaders(headers);
  for (const QStringList& row : content->rows) {
    std::vector<std::string> cells;
    cells.reserve(row.size());
    for (const QString& value : row) {
      cells.push_back(ToStd(value));
    }
    printer.AddRow(cells);
  }

  std::cout << std::endl;
  std::cout << "表 " << table << " 数据 (共 " << content->rows.size() << " 行)" << std::endl;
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

}  // namespace db_commands
