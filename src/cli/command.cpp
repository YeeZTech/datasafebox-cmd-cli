#include "command.h"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <utility>

#include "command_support.h"
#include "utils/table_printer.h"

namespace cli_support {

void CommandRegistry::Register(std::unique_ptr<Command> command) {
  commands_.push_back(std::move(command));
}

Command* CommandRegistry::Find(const std::string& action) const {
  for (const auto& command : commands_) {
    if (action == command->Name()) {
      return command.get();
    }
  }
  return nullptr;
}

int CommandRegistry::Dispatch(const AppContext& ctx, const std::string& action,
                              const CommandOptions& options,
                              const std::function<void()>& print_group_help) const {
  Command* match = Find(action);
  if (!match) {
    output::PrintError("未知操作: " + action);
    print_group_help();
    return kUnknownActionErrorCode;
  }
  return match->Run(ctx, options);
}

void CommandRegistry::PrintActionList() const {
  std::size_t width = 0;
  for (const auto& command : commands_) {
    width = std::max(width, std::char_traits<char>::length(command->Name()));
  }

  for (const auto& command : commands_) {
    std::cout << "  " << std::left << std::setw(static_cast<int>(width)) << command->Name() << " "
              << command->Summary() << std::endl;
  }
}

void CommandRegistry::PrintActionHelp(const std::string& action,
                                      const std::function<void()>& print_group_help) const {
  const Command* match = Find(action);
  if (!match) {
    print_group_help();
    return;
  }
  match->PrintHelp();
}

}  // namespace cli_support
