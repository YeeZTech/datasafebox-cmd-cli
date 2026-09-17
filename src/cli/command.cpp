#include "command.h"

#include <QString>
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <utility>

#include "command_support.h"
#include "telemetry/sentry_client.h"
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
    // 不上报：敲错子命令是用户的正常处境，已经打了帮助。现在默认就不报，
    // 无需再显式标记（见 telemetry::MarkInternalError 的注释）。
    return kUnknownActionErrorCode;
  }
  // 这里是唯一同时知道"哪个命令"的位置（组名由各 <group>_commands.cpp 传入，
  // 动作名在这一层解析）。打成 tag 后 Sentry 上就能按命令聚合与筛选。
  telemetry::SetTag(QStringLiteral("command"), QString::fromStdString(action));
  telemetry::AddBreadcrumb(QStringLiteral("command"), QStringLiteral("info"),
                           QString::fromStdString("执行 " + action));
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
