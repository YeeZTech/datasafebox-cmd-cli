#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_AUDIT_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_AUDIT_COMMANDS_H_

#include "command_parser.h"

namespace audit_commands {
int Execute(const std::string& action, const CommandOptions& options);

int List(const CommandOptions& options);
int InstanceDetail(const CommandOptions& options);
int AuditInstance(const CommandOptions& options);
int WhitelistDetail(const CommandOptions& options);
int AuditWhitelist(const CommandOptions& options);
int ExportDetail(const CommandOptions& options);
int AuditExport(const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);
}  // namespace audit_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_AUDIT_COMMANDS_H_
