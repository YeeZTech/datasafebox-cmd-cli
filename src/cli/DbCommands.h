#ifndef DB_COMMANDS_H
#define DB_COMMANDS_H

#include <string>
#include "CommandParser.h"

namespace DbCommands {
    int execute(const std::string& action, const CommandOptions& options);
    int show(const CommandOptions& options);
    int listTables(const CommandOptions& options);
    void printHelp();
    void printActionHelp(const std::string& action);
}

#endif // DB_COMMANDS_H
