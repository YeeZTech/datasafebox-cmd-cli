#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace message_commands {

std::unique_ptr<cli_support::Command> MakeListCommand();
std::unique_ptr<cli_support::Command> MakeShowCommand();
std::unique_ptr<cli_support::Command> MakeReadCommand();
std::unique_ptr<cli_support::Command> MakeReadAllCommand();
std::unique_ptr<cli_support::Command> MakeDeleteMessageCommand();

}  // namespace message_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_ACTIONS_H_
