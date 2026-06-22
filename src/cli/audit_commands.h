#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_AUDIT_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_AUDIT_COMMANDS_H_

#include <string>

#include "command_parser.h"

namespace audit_commands {

int Execute(const std::string& action, const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);

}  // namespace audit_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_AUDIT_COMMANDS_H_
