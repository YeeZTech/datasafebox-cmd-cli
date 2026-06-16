#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_CONFIG_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_CONFIG_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace config_commands {

std::unique_ptr<cli_support::Command> MakeUseCommand();
std::unique_ptr<cli_support::Command> MakeShowCommand();

}  // namespace config_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_CONFIG_ACTIONS_H_
