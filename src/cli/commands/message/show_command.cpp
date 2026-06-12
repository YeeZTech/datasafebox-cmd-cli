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

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "查看消息详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);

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

  std::cout << std::endl;
  std::cout << "消息详情" << std::endl;

  std::string event = "-";
  if (!message->extra_info.empty()) {
    auto extra_obj = json_helper::ParseJsonObject(message->extra_info);
    auto event_it = extra_obj.find("event");
    if (event_it != extra_obj.end() && !event_it->second.empty()) {
      event = event_it->second;
    }
  }

  std::vector<std::pair<std::string, std::string>> items = {
      {"消息编号", message->message_code}, {"事件", event}, {"内容", message->content}};
  items.push_back({"时间", message->created_at});
  output::PrintDetailBox("消息详情", items);

  services::ApplyAutoSubmitTarget target;
  services::AutoSubmitSummary auto_submit_summary;
  if (BuildMessageAutoSubmitTarget(message->extra_info, message->created_at, target)) {
    services::AutoSubmitService(runtime.db, runtime.api)
        .SubmitApplyTarget(runtime.token, runtime.current_user, target, auto_submit_summary);
  }
  if (auto_submit_summary.HasAttempts()) {
    std::cout << std::endl;
    services::PrintAutoSubmitSummary(auto_submit_summary);
  }

  // Mark as read after viewing
  if (!message->read) {
    int update_rc = UpdateMessageOnBackend(runtime, message->message_code, 1, -1, "标记消息已读");
    if (update_rc != 0) {
      return update_rc;
    }

    if (!runtime.db.MarkMessageAsReadByCode(message->message_code)) {
      output::PrintError("标记消息失败");
      return 1;
    }
  }

  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "查看消息详情 (dv message show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message show <消息编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 查看消息详情时，符合条件的已授权应用白名单/文件导出消息会自动提交内核。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message show M17726119432052285" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

int Show(const CommandOptions& options) {
  return ShowCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace message_commands
