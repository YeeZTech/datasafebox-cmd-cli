#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_MESSAGE_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_MESSAGE_COMMANDS_H_

#include "command_parser.h"

namespace message_commands {
int Execute(const std::string& action, const CommandOptions& options);

int List(const CommandOptions& options);
int Show(const CommandOptions& options);
int Read(const CommandOptions& options);
int ReadAll(const CommandOptions& options);
int DeleteMessage(const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);
}  // namespace message_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_MESSAGE_COMMANDS_H_
