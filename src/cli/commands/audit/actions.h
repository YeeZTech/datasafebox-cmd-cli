#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace audit_commands {

std::unique_ptr<cli_support::Command> MakeListCommand();
std::unique_ptr<cli_support::Command> MakeInstanceDetailCommand();
std::unique_ptr<cli_support::Command> MakeAuditInstanceCommand();
std::unique_ptr<cli_support::Command> MakeWhitelistDetailCommand();
std::unique_ptr<cli_support::Command> MakeAuditWhitelistCommand();
std::unique_ptr<cli_support::Command> MakeExportDetailCommand();
std::unique_ptr<cli_support::Command> MakeAuditExportCommand();

}  // namespace audit_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_ACTIONS_H_
