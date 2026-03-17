#ifndef AUDIT_COMMANDS_H
#define AUDIT_COMMANDS_H

#include "CommandParser.h"

namespace AuditCommands {
    int execute(const std::string& action, const CommandOptions& options);
    
    int list(const CommandOptions& options);
    int instanceDetail(const CommandOptions& options);
    int auditInstance(const CommandOptions& options);
    int whitelistDetail(const CommandOptions& options);
    int auditWhitelist(const CommandOptions& options);
    int exportDetail(const CommandOptions& options);
    int auditExport(const CommandOptions& options);
    
    void printHelp();
    void printActionHelp(const std::string& action);
}

#endif // AUDIT_COMMANDS_H
