#ifndef INSTANCE_COMMANDS_H
#define INSTANCE_COMMANDS_H

#include "CommandParser.h"

namespace InstanceCommands {
    int execute(const std::string& action, const CommandOptions& options);
    
    int create(const CommandOptions& options);
    int list(const CommandOptions& options);
    int show(const CommandOptions& options);
    int start(const CommandOptions& options);
    int deleteInstance(const CommandOptions& options);
    int addWhitelist(const CommandOptions& options);
    int removeWhitelist(const CommandOptions& options);
    int importFile(const CommandOptions& options);
    int exportFile(const CommandOptions& options);
    int submit(const CommandOptions& options);
    
    void printHelp();
    void printActionHelp(const std::string& action);
}

#endif // INSTANCE_COMMANDS_H
