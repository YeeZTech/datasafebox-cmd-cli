#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace auth_commands {

std::unique_ptr<cli_support::Command> MakeLoginCommand();
std::unique_ptr<cli_support::Command> MakeLogoutCommand();
std::unique_ptr<cli_support::Command> MakeWhoAmICommand();

}  // namespace auth_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_ACTIONS_H_
