#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/message/actions.h"
#include "cli/commands/message/common.h"
#include "utils/table_printer.h"

namespace message_commands {
namespace {

using cli_support::ToStd;

class ReadAllCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "read-all"; }
  const char* Summary() const override { return "标记所有消息为已读"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ReadAllCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)options;
  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const bridge::OpResult result = runtime.bridge.ReadAllMessages();
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("所有消息已标记为已读。");
  return 0;
}

void ReadAllCommand::PrintHelp() const {
  std::cout << "标记所有消息为已读 (dv message read-all)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message read-all" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message read-all" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeReadAllCommand() {
  return std::make_unique<ReadAllCommand>();
}

}  // namespace message_commands
