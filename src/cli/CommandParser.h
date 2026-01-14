#ifndef COMMAND_PARSER_H
#define COMMAND_PARSER_H

#include <string>
#include <vector>
#include <map>
#include <functional>

struct CommandOptions {
    std::map<std::string, std::string> options;
    std::vector<std::string> positionalArgs;
    std::string format;  // output format: table, json
    bool noColor;
    bool quiet;
    bool debug;
    bool force;
    bool help;
    
    CommandOptions() : format("table"), noColor(false), quiet(false), debug(false), force(false), help(false) {}
    
    bool hasOption(const std::string& key) const {
        return options.find(key) != options.end();
    }
    
    std::string getOption(const std::string& key, const std::string& defaultValue = "") const {
        auto it = options.find(key);
        return (it != options.end()) ? it->second : defaultValue;
    }
    
    std::string getPositionalArg(size_t index, const std::string& defaultValue = "") const {
        return (index < positionalArgs.size()) ? positionalArgs[index] : defaultValue;
    }
};

class CommandParser {
public:
    CommandParser(int argc, char* argv[]);
    
    // Get parsed command group (auth, domain, instance, audit, message)
    std::string getCommandGroup() const { return m_commandGroup; }
    
    // Get parsed action (login, list, create, etc.)
    std::string getAction() const { return m_action; }
    
    // Get parsed options
    const CommandOptions& getOptions() const { return m_options; }
    
    // Execute the parsed command
    int execute();
    
    // Print help message
    void printHelp() const;
    void printVersion() const;

private:
    std::string m_commandGroup;
    std::string m_action;
    CommandOptions m_options;
    std::vector<std::string> m_args;
    
    void parseArgs(int argc, char* argv[]);
    void parseGlobalOptions();
};

#endif // COMMAND_PARSER_H
