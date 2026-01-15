#ifndef DOMAIN_COMMANDS_H
#define DOMAIN_COMMANDS_H

#include "CommandParser.h"

namespace DomainCommands {
    int execute(const std::string& action, const CommandOptions& options);
    
    int create(const CommandOptions& options);
    int list(const CommandOptions& options);
    int show(const CommandOptions& options);
    int close(const CommandOptions& options);
    int addUser(const CommandOptions& options);
    int removeUser(const CommandOptions& options);
    int update(const CommandOptions& options);
    int encrypt(const CommandOptions& options);
    
    void printHelp();
    void printActionHelp(const std::string& action);
}

#endif // DOMAIN_COMMANDS_H
