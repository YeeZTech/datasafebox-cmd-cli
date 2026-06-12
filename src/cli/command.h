#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app_context.h"
#include "command_parser.h"

namespace cli_support {

// One CLI action (e.g. `dv instance create`). Implementations live one-per-file under
// src/cli/commands/<group>/ and are assembled into a CommandRegistry by the group module.
class Command {
 public:
  virtual ~Command() = default;

  virtual const char* Name() const = 0;
  virtual const char* Summary() const = 0;
  virtual int Run(const AppContext& ctx, const CommandOptions& options) = 0;
  virtual void PrintHelp() const = 0;
};

// Owns the commands of one group and dispatches actions to them.
class CommandRegistry {
 public:
  void Register(std::unique_ptr<Command> command);

  // Runs the named action; unknown actions print an error plus the group help and return
  // kUnknownActionErrorCode.
  int Dispatch(const AppContext& ctx, const std::string& action, const CommandOptions& options,
               const std::function<void()>& print_group_help) const;

  // Prints "  <name> <summary>" lines with aligned names.
  void PrintActionList() const;

  // Prints the action's own help, or the group help for unknown actions.
  void PrintActionHelp(const std::string& action,
                       const std::function<void()>& print_group_help) const;

 private:
  Command* Find(const std::string& action) const;

  std::vector<std::unique_ptr<Command>> commands_;
};

}  // namespace cli_support

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_H_
