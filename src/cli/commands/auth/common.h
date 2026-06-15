#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_COMMON_H_

#include <string>

// Helpers shared by the auth command implementations. Internal to this command group.
namespace auth_commands {

std::string TrimTrailingSlashes(std::string value);
std::string UrlEncode(const std::string& value);

}  // namespace auth_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUTH_COMMON_H_
