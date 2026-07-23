#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_TRANSFER_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_TRANSFER_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace transfer_commands {

std::unique_ptr<cli_support::Command> MakeReceiveCommand();

}  // namespace transfer_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_TRANSFER_ACTIONS_H_
