#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_AUTH_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_AUTH_COMMANDS_H_

#include "command_parser.h"

namespace auth_commands {
int Execute(const std::string& action, const CommandOptions& options);

int Login(const CommandOptions& options);
int Logout(const CommandOptions& options);
int WhoAmI(const CommandOptions& options);

// Helper to check if user is logged in
bool IsLoggedIn();
std::string GetCurrentUser();

// Sync helpers
void TriggerSync(const std::string& username);

void PrintHelp();
void PrintActionHelp(const std::string& action);
}  // namespace auth_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_AUTH_COMMANDS_H_
