#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_AUTH_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_AUTH_COMMANDS_H_

#include <string>

#include "command_parser.h"

namespace auth_commands {

int Execute(const std::string& action, const CommandOptions& options);

bool IsLoggedIn();
std::string GetCurrentUser();

void PrintHelp();
void PrintActionHelp(const std::string& action);

}  // namespace auth_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_AUTH_COMMANDS_H_
