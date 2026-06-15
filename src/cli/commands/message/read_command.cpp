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

using cli_support::ToQ;
using cli_support::ToStd;

class ReadCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "read"; }
  const char* Summary() const override { return "标记消息为已读"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ReadCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string message_code = options.GetPositionalArg(0);
  if (message_code.empty()) {
    output::PrintError("请提供消息编号");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const auto message = FindMessageByCode(runtime, message_code);
  if (!message.has_value()) {
    output::PrintError("未找到消息: " + message_code);
    return cli_support::kNotFoundErrorCode;
  }
  if (message->read_status != 0) {
    output::PrintInfo("消息已是已读状态。");
    return 0;
  }

  const bridge::OpResult result = runtime.bridge.ReadMessage(ToQ(message_code));
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("消息 \"" + message_code + "\" 已标记为已读。");
  return 0;
}

void ReadCommand::PrintHelp() const {
  std::cout << "标记消息为已读 (dv message read)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message read <消息编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message read MSG_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeReadCommand() { return std::make_unique<ReadCommand>(); }

}  // namespace message_commands
