#include "message_commands.h"

#include <iostream>
#include <set>

#include "auth_commands.h"
#include "command_support.h"
#include "db/database.h"
#include "instance_commands.h"
#include "net/api_client.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace {

const char kCreateInstancePassEvent[] = "MSG_CREATE_INSTANCE_PASS";
const char kWhitelistPassEvent[] = "MSG_ADD_PROCESS_WHITELIST_PASS";
const char kExportPassEvent[] = "MSG_EXPORT_FILE_PASS";
const char kApprovedInstanceMessagePrefix[] = "您的实例化安全域申请“";
const char kApprovedInstanceMessageMiddle[] = "”已被“";
const char kApprovedInstanceMessageSuffix[] = "”审核通过，可在安全域实例详情中进行查看。";

void PrintListHelp() {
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

void PrintShowHelp() {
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

void PrintReadHelp() {
  std::cout << "标记消息为已读 (dv message read)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message read <消息编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message read M17726119432052285" << std::endl;
}

void PrintReadAllHelp() {
  std::cout << "标记所有消息为已读 (dv message read-all)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv message read-all" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message read-all" << std::endl;
}

void PrintDeleteHelp() {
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

std::string ParseMessageEvent(const std::string& extra_info) {
  if (extra_info.empty()) {
    return "";
  }

  auto extra_obj = json_helper::ParseJsonObject(extra_info);
  auto event_it = extra_obj.find("event");
  if (event_it == extra_obj.end()) {
    return "";
  }
  return event_it->second;
}

std::string PickExtraInfoValue(const std::map<std::string, std::string>& extra_obj,
                               const std::string& key, const std::string& alt = "") {
  auto it = extra_obj.find(key);
  if (it != extra_obj.end() && !it->second.empty()) {
    return it->second;
  }
  if (!alt.empty()) {
    it = extra_obj.find(alt);
    if (it != extra_obj.end()) {
      return it->second;
    }
  }
  return "";
}

bool ParseApprovedFlag(const std::string& value) {
  return value == "1" || value == "true" || value == "TRUE";
}

bool BuildMessageAutoSubmitTarget(const std::string& extra_info, const std::string& created_at,
                                  instance_commands::internal::ApplyAutoSubmitTarget& target) {
  target = {};
  if (extra_info.empty()) {
    return false;
  }

  auto extra_obj = json_helper::ParseJsonObject(extra_info);
  const std::string event = PickExtraInfoValue(extra_obj, "event");
  if (event != kWhitelistPassEvent && event != kExportPassEvent) {
    return false;
  }
  if (!ParseApprovedFlag(PickExtraInfoValue(extra_obj, "isApproved", "is_approved"))) {
    return false;
  }

  target.apply_type = event == kWhitelistPassEvent ? 1 : 2;
  target.domain_code = PickExtraInfoValue(extra_obj, "domainCode", "domain_code");
  target.instance_code = PickExtraInfoValue(extra_obj, "instanceCode", "instance_code");
  target.apply_code = PickExtraInfoValue(extra_obj, "applyCode", "apply_code");
  target.file_code = PickExtraInfoValue(extra_obj, "fileCode", "file_code");
  target.apply_time = created_at;
  return true;
}

std::string ParseMessageInstanceName(const std::string& extra_info) {
  if (extra_info.empty()) {
    return "";
  }

  auto extra_obj = json_helper::ParseJsonObject(extra_info);
  auto instance_name_it = extra_obj.find("instanceName");
  if (instance_name_it != extra_obj.end() && !instance_name_it->second.empty()) {
    return instance_name_it->second;
  }
  instance_name_it = extra_obj.find("instance_name");
  if (instance_name_it != extra_obj.end()) {
    return instance_name_it->second;
  }
  return "";
}

std::string ExtractApprovedInstanceNameFromContent(const std::string& content) {
  if (content.rfind(kApprovedInstanceMessagePrefix, 0) != 0) {
    return "";
  }

  const size_t instance_name_start = std::string(kApprovedInstanceMessagePrefix).size();
  const size_t middle_pos = content.find(kApprovedInstanceMessageMiddle, instance_name_start);
  if (middle_pos == std::string::npos || middle_pos == instance_name_start) {
    return "";
  }

  const size_t reviewer_name_start =
      middle_pos + std::string(kApprovedInstanceMessageMiddle).size();
  const size_t suffix_pos = content.find(kApprovedInstanceMessageSuffix, reviewer_name_start);
  if (suffix_pos == std::string::npos || suffix_pos == reviewer_name_start) {
    return "";
  }
  if (suffix_pos + std::string(kApprovedInstanceMessageSuffix).size() != content.size()) {
    return "";
  }

  return content.substr(instance_name_start, middle_pos - instance_name_start);
}

bool ExtractPendingStartInstanceName(const api_client::Client::MessageListItem& message,
                                     std::string& instance_name) {
  instance_name.clear();
  if (message.read) {
    return false;
  }

  const std::string event = ParseMessageEvent(message.extra_info);
  const std::string content_instance_name = ExtractApprovedInstanceNameFromContent(message.content);
  if (event == kCreateInstancePassEvent) {
    instance_name = ParseMessageInstanceName(message.extra_info);
    if (instance_name.empty()) {
      instance_name = content_instance_name;
    }
    return !instance_name.empty();
  }

  if (!content_instance_name.empty()) {
    instance_name = content_instance_name;
    return true;
  }
  return false;
}

bool ShouldPrintPendingStartHint(Database& db, const std::string& instance_name) {
  if (instance_name.empty()) {
    return false;
  }

  std::string error;
  auto instance = db.GetDomainInstance(instance_name, &error);
  return instance && instance->status != "运行中";
}

std::vector<std::string> CollectPendingStartHintInstances(
    Database& db, const std::vector<api_client::Client::MessageListItem>& messages) {
  std::vector<std::string> instance_names;
  std::set<std::string> seen_instance_names;
  for (const auto& message : messages) {
    std::string instance_name;
    if (!ExtractPendingStartInstanceName(message, instance_name)) {
      continue;
    }
    if (!seen_instance_names.insert(instance_name).second) {
      continue;
    }
    if (!ShouldPrintPendingStartHint(db, instance_name)) {
      continue;
    }
    instance_names.push_back(instance_name);
  }
  return instance_names;
}

void PrintPendingStartHints(const std::vector<std::string>& instance_names) {
  if (instance_names.empty()) {
    return;
  }

  std::cout << std::endl;
  for (const auto& instance_name : instance_names) {
    output::PrintInfo("【消息列表中包含已授权但未启动的安全域实例。请执行 “dv instance start " +
                      instance_name + "” 命令启动该实例，启动成功后方可继续后续业务流程。】");
  }
  std::cout << std::endl;
}

int PrepareMessageRuntime(cli_support::CommandRuntime* runtime, bool require_token = false,
                          const std::string& missing_token_error = "未找到当前登录用户的 token") {
  return cli_support::PrepareRuntime(
      runtime, cli_support::RuntimeRequirements(true, require_token, missing_token_error));
}

int UpdateMessageOnBackend(cli_support::CommandRuntime& runtime, const std::string& message_code,
                           int is_read, int is_delete, const std::string& action_text) {
  if (!runtime.api.Enabled()) {
    return 0;
  }
  if (runtime.token.empty() || message_code.empty()) {
    output::PrintError("缺少token或messageCode，无法调用 /api/message/update");
    return 1;
  }
  if (!runtime.api.UpdateMessage(runtime.token, message_code, is_read, is_delete)) {
    output::PrintError("调用后端接口失败: " + action_text);
    return 1;
  }
  return 0;
}

const cli_support::CommandAction kActions[] = {
    {"list", "查看消息列表", message_commands::List, PrintListHelp},
    {"show", "查看消息详情", message_commands::Show, PrintShowHelp},
    {"read", "标记消息为已读", message_commands::Read, PrintReadHelp},
    {"read-all", "标记所有消息为已读", message_commands::ReadAll, PrintReadAllHelp},
    {"delete", "删除消息", message_commands::DeleteMessage, PrintDeleteHelp},
};

}  // namespace

namespace message_commands {

int Execute(const std::string& action, const CommandOptions& options) {
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  if (options.help) {
    PrintActionHelp(action);
    return 0;
  }

  int login_rc = cli_support::RequireLoggedIn();
  if (login_rc != 0) {
    return login_rc;
  }

  return cli_support::DispatchAction(action, options, kActions, PrintHelp);
}

int List(const CommandOptions& options) {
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

  cli_support::CommandRuntime runtime;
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

  instance_commands::internal::AutoSubmitSummary auto_submit_summary;
  std::set<std::string> processed_whitelist_apply_codes;
  for (const auto& msg : list_result.items) {
    instance_commands::internal::ApplyAutoSubmitTarget target;
    if (!BuildMessageAutoSubmitTarget(msg.extra_info, msg.created_at, target)) {
      continue;
    }
    if (target.apply_type == 1 && !target.apply_code.empty()) {
      auto insert_result = processed_whitelist_apply_codes.insert(target.apply_code);
      if (!insert_result.second) {
        continue;
      }
    }
    instance_commands::internal::AutoSubmitApplyTarget(
        runtime.db, runtime.api, runtime.token, runtime.current_user, target, auto_submit_summary);
  }
  if (auto_submit_summary.HasAttempts()) {
    std::cout << std::endl;
    instance_commands::internal::PrintAutoSubmitSummary(auto_submit_summary);
  }

  return 0;
}

int Show(const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);

  if (message_code.empty()) {
    output::PrintError("请提供消息编号");
    return 2;
  }

  cli_support::CommandRuntime runtime;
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

  instance_commands::internal::ApplyAutoSubmitTarget target;
  instance_commands::internal::AutoSubmitSummary auto_submit_summary;
  if (BuildMessageAutoSubmitTarget(message->extra_info, message->created_at, target)) {
    instance_commands::internal::AutoSubmitApplyTarget(
        runtime.db, runtime.api, runtime.token, runtime.current_user, target, auto_submit_summary);
  }
  if (auto_submit_summary.HasAttempts()) {
    std::cout << std::endl;
    instance_commands::internal::PrintAutoSubmitSummary(auto_submit_summary);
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

int Read(const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);

  if (message_code.empty()) {
    output::PrintError("请提供消息编号");
    return 2;
  }

  cli_support::CommandRuntime runtime;
  int runtime_rc = PrepareMessageRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  auto message = runtime.db.GetMessageByCode(runtime.current_user, message_code);
  if (!message) {
    output::PrintError("未找到消息: " + message_code);
    return 5;
  }

  if (message->read) {
    output::PrintInfo("消息 \"" + message_code + "\" 已经是已读状态。");
    return 0;
  }

  int update_rc = UpdateMessageOnBackend(runtime, message->message_code, 1, -1, "标记消息已读");
  if (update_rc != 0) {
    return update_rc;
  }

  if (!runtime.db.MarkMessageAsReadByCode(message->message_code)) {
    output::PrintError("标记消息失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("消息 \"" + message_code + "\" 已标记为已读。");

  return 0;
}

int ReadAll(const CommandOptions& /*options*/) {
  cli_support::CommandRuntime runtime;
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

int DeleteMessage(const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);
  bool force = options.force;

  if (message_code.empty()) {
    output::PrintError("请提供消息编号");
    return 2;
  }

  cli_support::CommandRuntime runtime;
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

void PrintHelp() {
  std::cout << "消息中心命令 (dv message)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  cli_support::PrintActionList(kActions);
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  --filter <条件>  过滤: all (默认) / unread" << std::endl;
  std::cout << "  --page <页码>    页码，默认为 1" << std::endl;
  std::cout << "  --size <数量>    每页数量，默认为 10" << std::endl;
  std::cout << std::endl;
  std::cout << "delete 选项:" << std::endl;
  std::cout << "  --force  跳过确认" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv message list" << std::endl;
  std::cout << "  dv message list --filter unread" << std::endl;
  std::cout << "  dv message show msg_001" << std::endl;
  std::cout << "  dv message read msg_001" << std::endl;
  std::cout << "  dv message read-all" << std::endl;
  std::cout << "  dv message delete msg_001" << std::endl;
}

void PrintActionHelp(const std::string& action) {
  cli_support::PrintActionHelp(action, kActions, PrintHelp);
}

}  // namespace message_commands
