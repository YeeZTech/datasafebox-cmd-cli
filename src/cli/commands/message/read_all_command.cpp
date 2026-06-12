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

class ReadAllCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "read-all"; }
  const char* Summary() const override { return "标记所有消息为已读"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ReadAllCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = PrepareMessageRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  auto messages = runtime.db.GetMessages(runtime.current_user, "all");

  for (const auto& msg : messages) {
    if (!msg.read) {
      int update_rc = UpdateMessageOnBackend(runtime, msg.message_code, 1, -1, "标记消息已读");
      if (update_rc != 0) {
        return update_rc;
      }
    }
  }

  int count = runtime.db.MarkAllMessagesAsRead(runtime.current_user);

  std::cout << std::endl;
  output::PrintSuccess("已将所有消息标记为已读。(共 " + std::to_string(count) + " 条)");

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

int ReadAll(const CommandOptions& options) {
  return ReadAllCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace message_commands
