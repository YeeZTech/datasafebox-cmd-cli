#include "DbCommands.h"
#include "db/Database.h"
#include "utils/TablePrinter.h"
#include <iostream>

namespace DbCommands {

int execute(const std::string& action, const CommandOptions& options) {
    if (action.empty()) {
        printHelp();
        return 0;
    }

    if (options.help) {
        printActionHelp(action);
        return 0;
    }

    if (action == "show") {
        return show(options);
    } else if (action == "list-tables") {
        return listTables(options);
    } else {
        Output::printError("未知操作: " + action);
        printHelp();
        return 2;
    }
}

int show(const CommandOptions& options) {
    std::string table = options.getPositionalArg(0);
    if (table.empty()) {
        Output::printError("请提供表名。用法: dv db show <tablename>");
        return 2;
    }

    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows;
    if (!db.getTableData(table, columns, rows)) {
        Output::printError("表不存在或无法读取: " + table);
        return 1;
    }

    TablePrinter printer;
    printer.setColorEnabled(!options.noColor);
    printer.setHeaders(columns);
    for (const auto& row : rows) {
        printer.addRow(row);
    }

    std::cout << std::endl;
    std::cout << "表 " << table << " 数据 (共 " << rows.size() << " 行)" << std::endl;
    if (options.format == "json") {
        printer.printJson();
    } else {
        printer.print();
    }

    return 0;
}

int listTables(const CommandOptions& options) {
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    std::vector<std::string> tables;
    if (!db.listTables(tables)) {
        Output::printError("无法读取表列表");
        return 1;
    }

    TablePrinter printer;
    printer.setColorEnabled(!options.noColor);
    printer.setHeaders({"table"});
    for (const auto& t : tables) {
        printer.addRow({t});
    }

    std::cout << std::endl;
    std::cout << "数据库表列表 (共 " << tables.size() << " 张)" << std::endl;
    if (options.format == "json") {
        printer.printJson();
    } else {
        printer.print();
    }

    return 0;
}

void printHelp() {
    std::cout << "数据库调试命令 (dv db)" << std::endl;
    std::cout << std::endl;
    std::cout << "操作:" << std::endl;
    std::cout << "  show     显示指定表的所有数据" << std::endl;
    std::cout << "  list-tables  列出所有表" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv db show users" << std::endl;
    std::cout << "  dv db list-tables" << std::endl;
}

void printActionHelp(const std::string& action) {
    if (action == "show") {
        std::cout << "显示表数据 (dv db show)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv db show <tablename>" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv db show domain" << std::endl;
    } else if (action == "list-tables") {
        std::cout << "列出所有表 (dv db list-tables)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv db list-tables" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv db list-tables" << std::endl;
    } else {
        printHelp();
    }
}

} // namespace DbCommands
