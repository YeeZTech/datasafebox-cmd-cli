#ifndef MESSAGE_COMMANDS_H
#define MESSAGE_COMMANDS_H

#include "CommandParser.h"

namespace MessageCommands {
    int execute(const std::string& action, const CommandOptions& options);
    
    int list(const CommandOptions& options);
    int show(const CommandOptions& options);
    int read(const CommandOptions& options);
    int readAll(const CommandOptions& options);
    int deleteMessage(const CommandOptions& options);
    
    void printHelp();
    void printActionHelp(const std::string& action);
}

#endif // MESSAGE_COMMANDS_H
