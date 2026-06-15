#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace domain_commands {

std::unique_ptr<cli_support::Command> MakeCreateCommand();
std::unique_ptr<cli_support::Command> MakeListCommand();
std::unique_ptr<cli_support::Command> MakeShowCommand();
std::unique_ptr<cli_support::Command> MakeUpdateCommand();
std::unique_ptr<cli_support::Command> MakeCloseCommand();
std::unique_ptr<cli_support::Command> MakeDeleteCommand();
std::unique_ptr<cli_support::Command> MakeArchiveCommand();
std::unique_ptr<cli_support::Command> MakeUnarchiveCommand();
std::unique_ptr<cli_support::Command> MakeAddUserCommand();
std::unique_ptr<cli_support::Command> MakeRemoveUserCommand();
std::unique_ptr<cli_support::Command> MakeEncryptCommand();

}  // namespace domain_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_ACTIONS_H_
