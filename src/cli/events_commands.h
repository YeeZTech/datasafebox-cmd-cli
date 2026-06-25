#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_EVENTS_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_EVENTS_COMMANDS_H_

#include <string>

#include "command_parser.h"

namespace events_commands {

// `dv events` subscribes the daemon's kernel-event stream and prints each
// interception until interrupted (Ctrl-C). Optional --domain <id> filter.
int Execute(const std::string& action, const CommandOptions& options);
void PrintHelp();

}  // namespace events_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_EVENTS_COMMANDS_H_
