#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_PARSER_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_PARSER_H_

#include <functional>
#include <map>
#include <string>
#include <vector>

struct CommandOptions {
  std::map<std::string, std::string> options;
  std::vector<std::string> positional_args;
  // "--" 之后的原样参数：那是要被授权的程序的命令行，不是 dv 的选项。
  // 见 command_parser.cpp 的解析循环与 `dv instance add-whitelist`。
  std::vector<std::string> trailing_args;
  std::string format;  // output format: table, json
  std::string env;     // 本次调用的环境覆盖（--env）：test / prod，空表示未指定
  bool force;
  bool help;
  bool version;

  CommandOptions() : format("table"), force(false), help(false), version(false) {}

  bool HasOption(const std::string& key) const { return options.find(key) != options.end(); }

  std::string GetOption(const std::string& key, const std::string& default_value = "") const {
    auto it = options.find(key);
    return (it != options.end()) ? it->second : default_value;
  }

  std::string GetPositionalArg(size_t index, const std::string& default_value = "") const {
    return (index < positional_args.size()) ? positional_args[index] : default_value;
  }

  bool HasTrailingArgs() const { return !trailing_args.empty(); }
};

class CommandParser {
 public:
  CommandParser(int argc, char* argv[]);

  // Get parsed command group (auth, domain, instance, audit, message)
  std::string GetCommandGroup() const { return command_group_; }

  // Get parsed action (login, list, create, etc.)
  std::string GetAction() const { return action_; }

  // Get parsed options
  const CommandOptions& GetOptions() const { return options_; }

  // Execute the parsed command
  int Execute();

  // Print help message
  void PrintHelp() const;
  void PrintVersion() const;

 private:
  std::string command_group_;
  std::string action_;
  CommandOptions options_;
  std::vector<std::string> args_;

  void ParseArgs(int argc, char* argv[]);
  bool ShouldBypassArrearsCheck() const;
  int EnsureCommandAllowedByArrears() const;
};

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_PARSER_H_
