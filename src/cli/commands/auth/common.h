#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_COMMON_H_

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <sstream>

#include "cli/auth_commands.h"
#include "cli/command_support.h"
#include "db/database.h"
#include "net/api_client.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

// Helpers shared by the auth command implementations. Internal to this command group.
namespace auth_commands {

std::string TrimTrailingSlashes(std::string value);
std::string UrlEncode(const std::string& value);

}  // namespace auth_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_COMMON_H_
