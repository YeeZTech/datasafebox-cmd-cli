#include "db_commands.h"

#include <iostream>

#include "command_support.h"
#include "db/database.h"
#include "utils/table_printer.h"

namespace {

void PrintShowHelp() {
  std::cout << "显示表数据 (dv db show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv db show <tablename>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv db show domain" << std::endl;
}

void PrintListTablesHelp() {
  std::cout << "列出所有表 (dv db list-tables)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv db list-tables" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv db list-tables" << std::endl;
}

const cli_support::CommandAction kActions[] = {
    {"show", "显示指定表的所有数据", db_commands::Show, PrintShowHelp},
    {"list-tables", "列出所有表", db_commands::ListTables, PrintListTablesHelp},
};

}  // namespace

namespace db_commands {

int Execute(const std::string& action, const CommandOptions& options) {
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  if (options.help) {
    PrintActionHelp(action);
    return 0;
  }

  return cli_support::DispatchAction(action, options, kActions, PrintHelp);
}

int Show(const CommandOptions& options) {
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

int ListTables(const CommandOptions& options) {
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

void PrintHelp() {
  std::cout << "数据库调试命令 (dv db)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  cli_support::PrintActionList(kActions);
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv db show user" << std::endl;
  std::cout << "  dv db list-tables" << std::endl;
}

void PrintActionHelp(const std::string& action) {
  cli_support::PrintActionHelp(action, kActions, PrintHelp);
}

}  // namespace db_commands
