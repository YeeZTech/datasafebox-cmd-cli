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

class DeleteCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "delete"; }
  const char* Summary() const override { return "删除消息"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int DeleteCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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

  if (!options.force && !output::Confirm("确认删除消息 \"" + message_code + "\" ?")) {
    output::PrintInfo("已取消。");
    return 0;
  }

  const bridge::OpResult result = runtime.bridge.DeleteMessage(ToQ(message_code));
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("消息 \"" + message_code + "\" 已删除。");
  return 0;
}

void DeleteCommand::PrintHelp() const {
  std::cout << "删除消息 (dv message delete)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message delete <消息编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --force  跳过确认提示" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message delete MSG_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeDeleteCommand() {
  return std::make_unique<DeleteCommand>();
}

}  // namespace message_commands
