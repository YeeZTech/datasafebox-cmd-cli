#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DB_ACTIONS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DB_ACTIONS_H_

#include <memory>

#include "cli/command.h"

namespace db_commands {

std::unique_ptr<cli_support::Command> MakeShowCommand();
std::unique_ptr<cli_support::Command> MakeListTablesCommand();

}  // namespace db_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DB_ACTIONS_H_
