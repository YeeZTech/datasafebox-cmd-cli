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

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "查看消息详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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

  std::vector<std::pair<std::string, std::string>> items = {
      {"消息编号", ToStd(message->message_code)},
      {"状态", message->read_status != 0 ? "已读" : "未读"},
      {"时间", ToStd(bridge::FormatTimestamp(MessageTimestamp(*message)))},
      {"内容", ToStd(message->content)}};
  std::cout << std::endl;
  output::PrintDetailBox("消息详情", items);

  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "查看消息详情 (dv message show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message show <消息编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message show MSG_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

}  // namespace message_commands
