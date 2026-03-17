#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_DB_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_DB_COMMANDS_H_

#include <string>

#include "command_parser.h"

namespace db_commands {
int Execute(const std::string& action, const CommandOptions& options);
int Show(const CommandOptions& options);
int ListTables(const CommandOptions& options);
void PrintHelp();
void PrintActionHelp(const std::string& action);
}  // namespace db_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_DB_COMMANDS_H_
