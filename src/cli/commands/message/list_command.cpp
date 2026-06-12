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

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看消息列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string filter = options.GetOption("filter", "all");
  std::string page_str = options.GetOption("page", "1");
  std::string size_str = options.GetOption("size", "10");
  std::string format = options.format;

  int page = 1;
  int page_size = 10;
  std::string parse_error;
  if (!utils::ParsePositiveIntOption(page_str, "--page", 1, &page, &parse_error)) {
    output::PrintError(parse_error);
    return 2;
  }
  if (!utils::ParsePositiveIntOption(size_str, "--size", 10, &page_size, &parse_error)) {
    output::PrintError(parse_error);
    return 2;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = PrepareMessageRuntime(&runtime, true);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  if (!runtime.api.Enabled()) {
    output::PrintError("后端接口未启用，无法调用 /api/message/list");
    return 1;
  }

  int is_read = -1;
  if (filter == "unread") {
    is_read = 0;
  }

  auto list_result =
      runtime.api.ListMessages(runtime.token, runtime.current_user, page, page_size, is_read, -1);
  if (!list_result.ok) {
    output::PrintError(list_result.error.empty() ? "调用后端接口失败: 获取消息列表"
                                                 : ("调用后端接口失败: " + list_result.error));
    return 1;
  }

  const int effective_page_no = list_result.page_no > 0 ? list_result.page_no : page;
  const int effective_page_size = list_result.page_size > 0 ? list_result.page_size : page_size;
  const int total_messages = list_result.total_count >= 0
                                 ? list_result.total_count
                                 : static_cast<int>(list_result.items.size());
  const int total_pages =
      list_result.total_pages > 0
          ? list_result.total_pages
          : ((total_messages > 0 && effective_page_size > 0)
                 ? (total_messages + effective_page_size - 1) / effective_page_size
                 : 0);

  std::cout << std::endl;
  if (filter == "unread") {
    std::cout << "未读消息 (共 " << total_messages << " 条)" << std::endl;
  } else {
    std::cout << "消息列表 (共 " << total_messages << " 条)" << std::endl;
  }

  if (list_result.items.empty()) {
    output::PrintInfo("暂无消息。");
    return 0;
  }

  TablePrinter table;
  table.SetHeaders({"#", "消息编号", "状态", "内容", "时间"});

  for (size_t i = 0; i < list_result.items.size(); ++i) {
    const auto& msg = list_result.items[i];
    std::string status = msg.read ? "已读" : "未读";
    const int row_number = (effective_page_no - 1) * effective_page_size + static_cast<int>(i) + 1;
    table.AddRow(
        {std::to_string(row_number), msg.message_code, status, msg.content, msg.created_at});
  }

  if (format == "json") {
    table.PrintJson();
  } else {
    table.Print();
  }

  std::cout << std::endl;
  std::cout << "页码: " << effective_page_no << "/" << total_pages << std::endl;

  PrintPendingStartHints(CollectPendingStartHintInstances(runtime.db, list_result.items));

  services::AutoSubmitSummary auto_submit_summary;
  std::set<std::string> processed_whitelist_apply_codes;
  for (const auto& msg : list_result.items) {
    services::ApplyAutoSubmitTarget target;
    if (!BuildMessageAutoSubmitTarget(msg.extra_info, msg.created_at, target)) {
      continue;
    }
    if (target.apply_type == 1 && !target.apply_code.empty()) {
      auto insert_result = processed_whitelist_apply_codes.insert(target.apply_code);
      if (!insert_result.second) {
        continue;
      }
    }
    services::AutoSubmitService(runtime.db, runtime.api)
        .SubmitApplyTarget(runtime.token, runtime.current_user, target, auto_submit_summary);
  }
  if (auto_submit_summary.HasAttempts()) {
    std::cout << std::endl;
    services::PrintAutoSubmitSummary(auto_submit_summary);
  }

  return 0;
}

void ListCommand::PrintHelp() const {
  std::cout << "查看消息列表 (dv message list)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message list [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --filter <条件>  过滤: all (默认) / unread" << std::endl;
  std::cout << "  --page <页码>    页码，默认为 1" << std::endl;
  std::cout << "  --size <数量>    每页数量，默认为 10" << std::endl;
  std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
  std::cout << "  说明: 当前页中符合条件的已授权应用白名单/文件导出消息会自动提交内核。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message list" << std::endl;
  std::cout << "  dv message list --filter unread" << std::endl;
  std::cout << "  dv message list --page 2 --size 20" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

int List(const CommandOptions& options) {
  return ListCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace message_commands
