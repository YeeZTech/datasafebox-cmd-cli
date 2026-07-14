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

class ListTablesCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list-tables"; }
  const char* Summary() const override { return "列出本地域数据库的所有表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListTablesCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  bridge::OpResult query_status;
  const QStringList tables = runtime.bridge.ListDbTables(&query_status);
  int query_rc = 0;
  if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
    return query_rc;
  }

  TablePrinter printer;
  printer.SetHeaders({"table"});
  for (const QString& table : tables) {
    printer.AddRow({ToStd(table)});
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

}  // namespace db_commands
