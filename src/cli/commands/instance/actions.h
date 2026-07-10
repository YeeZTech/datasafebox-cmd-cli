#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace instance_commands {

std::unique_ptr<cli_support::Command> MakeCreateCommand();
std::unique_ptr<cli_support::Command> MakeListCommand();
std::unique_ptr<cli_support::Command> MakeShowCommand();
std::unique_ptr<cli_support::Command> MakeStartCommand();
std::unique_ptr<cli_support::Command> MakeDeleteInstanceCommand();
std::unique_ptr<cli_support::Command> MakeAddWhitelistCommand();
std::unique_ptr<cli_support::Command> MakeRemoveWhitelistCommand();
std::unique_ptr<cli_support::Command> MakeImportFileCommand();
std::unique_ptr<cli_support::Command> MakeResolveCommand();
std::unique_ptr<cli_support::Command> MakeExportFileCommand();
std::unique_ptr<cli_support::Command> MakeMonitorCommand();

}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_ACTIONS_H_
