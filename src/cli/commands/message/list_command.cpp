#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/message/actions.h"
#include "cli/commands/message/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace message_commands {
namespace {

using cli_support::ToStd;

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看消息列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string filter = options.GetOption("filter", "all");
  const std::string page_str = options.GetOption("page", "1");
  const std::string size_str = options.GetOption("size", "10");

  if (filter != "all" && filter != "unread") {
    output::PrintError("过滤条件必须是 all 或 unread (--filter)");
    return cli_support::kUnknownActionErrorCode;
  }

  int page = 1;
  int page_size = 10;
  std::string parse_error;
  if (!utils::ParsePositiveIntOption(page_str, "--page", 1, &page, &parse_error)) {
    output::PrintError(parse_error);
    return cli_support::kUnknownActionErrorCode;
  }
  if (!utils::ParsePositiveIntOption(size_str, "--size", 10, &page_size, &parse_error)) {
    output::PrintError(parse_error);
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  bridge::OpResult query_status;
  QList<dscc::MessageInfo> messages = SortedMessages(runtime, &query_status);
  int query_rc = 0;
  if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
    return query_rc;
  }
  if (filter == "unread") {
    QList<dscc::MessageInfo> unread;
    for (const dscc::MessageInfo& message : messages) {
      if (message.read_status == 0) {
        unread.append(message);
      }
    }
    messages = unread;
  }

  const int total_messages = messages.size();
  const int total_pages = total_messages > 0 ? (total_messages + page_size - 1) / page_size : 0;

  std::cout << std::endl;
  if (filter == "unread") {
    std::cout << "未读消息 (共 " << total_messages << " 条)" << std::endl;
  } else {
    std::cout << "消息列表 (共 " << total_messages << " 条)" << std::endl;
  }

  const int start = (page - 1) * page_size;
  if (total_messages == 0 || start >= total_messages) {
    output::PrintInfo("暂无消息。");
    return 0;
  }

  TablePrinter table;
  table.SetHeaders({"#", "消息编号", "状态", "内容", "时间"});
  const int end = std::min(start + page_size, total_messages);
  for (int i = start; i < end; ++i) {
    const dscc::MessageInfo& message = messages[i];
    table.AddRow({std::to_string(i + 1), ToStd(message.message_code),
                  message.read_status != 0 ? "已读" : "未读", ToStd(message.content),
                  ToStd(bridge::FormatTimestamp(MessageTimestamp(message)))});
  }

  if (options.format == "json") {
    table.PrintJson();
  } else {
    table.Print();
  }

  std::cout << std::endl;
  std::cout << "页码: " << page << "/" << total_pages << std::endl;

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
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message list" << std::endl;
  std::cout << "  dv message list --filter unread" << std::endl;
  std::cout << "  dv message list --page 2 --size 20" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

}  // namespace message_commands
