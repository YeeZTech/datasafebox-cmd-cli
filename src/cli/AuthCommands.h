#ifndef AUTH_COMMANDS_H
#define AUTH_COMMANDS_H

#include "CommandParser.h"

namespace AuthCommands {
    int execute(const std::string& action, const CommandOptions& options);
    
    int login(const CommandOptions& options);
    int registerUser(const CommandOptions& options);
    int logout(const CommandOptions& options);
    int whoami(const CommandOptions& options);
    
    // Helper to check if user is logged in
    bool isLoggedIn();
    std::string getCurrentUser();
    
    // Sync helpers
    void triggerSync(const std::string& username);
    
    void printHelp();
    void printActionHelp(const std::string& action);
}

#endif // AUTH_COMMANDS_H
