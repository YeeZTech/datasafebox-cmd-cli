#include <iostream>
#include <set>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/message/actions.h"
#include "cli/commands/message/common.h"
#include "cli/instance_commands.h"
#include "cli/message_commands.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/auto_submit_service.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace message_commands {
namespace {

class DeleteMessageCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "delete"; }
  const char* Summary() const override { return "删除消息"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int DeleteMessageCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);
  bool force = options.force;

  if (message_code.empty()) {
    output::PrintError("请提供消息编号");
    return 2;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = PrepareMessageRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  auto message = runtime.db.GetMessageByCode(runtime.current_user, message_code);
  if (!message) {
    output::PrintError("未找到消息: " + message_code);
    return 5;
  }

  if (!force) {
    if (!output::Confirm("确认删除消息 \"" + message_code + "\"？", false)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }
  int update_rc = UpdateMessageOnBackend(runtime, message->message_code, -1, 1, "删除消息");
  if (update_rc != 0) {
    return update_rc;
  }

  if (!runtime.db.DeleteMessageByCode(message->message_code)) {
    output::PrintError("删除消息失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("消息 \"" + message_code + "\" 已删除。");

  return 0;
}

void DeleteMessageCommand::PrintHelp() const {
  std::cout << "删除消息 (dv message delete)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message delete <消息编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --force  跳过确认提示" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message delete M17726119432052285" << std::endl;
  std::cout << "  dv message delete M17726119432052285 --force" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeDeleteMessageCommand() {
  return std::make_unique<DeleteMessageCommand>();
}

int DeleteMessage(const CommandOptions& options) {
  return DeleteMessageCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace message_commands
