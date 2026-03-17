#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_

#include "command_parser.h"

namespace instance_commands {
int Execute(const std::string& action, const CommandOptions& options);

int Create(const CommandOptions& options);
int List(const CommandOptions& options);
int Show(const CommandOptions& options);
int Start(const CommandOptions& options);
int DeleteInstance(const CommandOptions& options);
int AddWhitelist(const CommandOptions& options);
int RemoveWhitelist(const CommandOptions& options);
int ImportFile(const CommandOptions& options);
int ExportFile(const CommandOptions& options);
int Submit(const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);
}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
