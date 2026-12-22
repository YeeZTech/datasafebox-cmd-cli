#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/message/actions.h"
#include "cli/commands/message/common.h"
#include "cli/sdk_facade.h"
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

  bool is_read = message->read_status != 0;
  std::string mark_read_warning;
  if (!is_read) {
    const bridge::OpResult read_result = runtime.bridge.ReadMessage(message->message_code);
    if (read_result.ok) {
      is_read = true;
    } else {
      mark_read_warning = ToStd(read_result.error);
      if (mark_read_warning.empty()) {
        mark_read_warning = "未知错误";
      }
    }
  }

  std::vector<std::pair<std::string, std::string>> items = {
      {"消息编号", ToStd(message->message_code)},
      {"状态", is_read ? "已读" : "未读"},
      {"时间", ToStd(bridge::FormatTimestamp(MessageTimestamp(*message)))},
      {"内容", ToStd(message->content)}};
  std::cout << std::endl;
  output::PrintDetailBox("消息详情", items);
  if (!mark_read_warning.empty()) {
    output::PrintWarning("自动标记已读失败: " + mark_read_warning);
  }

  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "查看消息详情 (dv message show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message show <消息编号>" << std::endl;
  std::cout << "说明: 查看未读消息时会自动标记为已读。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message show MSG_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

}  // namespace message_commands
