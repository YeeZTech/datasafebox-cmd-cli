#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_DOMAIN_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_DOMAIN_COMMANDS_H_

#include <string>

#include "command_parser.h"

namespace domain_commands {

int Execute(const std::string& action, const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);

}  // namespace domain_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_DOMAIN_COMMANDS_H_
