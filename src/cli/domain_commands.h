#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_DOMAIN_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_DOMAIN_COMMANDS_H_

#include "command_parser.h"

namespace domain_commands {
int Execute(const std::string& action, const CommandOptions& options);

int Create(const CommandOptions& options);
int List(const CommandOptions& options);
int Show(const CommandOptions& options);
int Update(const CommandOptions& options);
int Close(const CommandOptions& options);
int AddUser(const CommandOptions& options);
int RemoveUser(const CommandOptions& options);
int Encrypt(const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);
}  // namespace domain_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_DOMAIN_COMMANDS_H_
