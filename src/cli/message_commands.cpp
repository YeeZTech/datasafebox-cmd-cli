#include "message_commands.h"

#include <iostream>
#include <sstream>

#include "auth_commands.h"
#include "db/database.h"
#include "net/api_client.h"
#include "net/sync_manager.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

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

  if (!auth_commands::IsLoggedIn()) {
    output::PrintError("请先登录。使用 'dv auth login' 登录。");
    return 3;
  }

  if (action == "list") {
    return List(options);
  } else if (action == "show") {
    return Show(options);
  } else if (action == "read") {
    return Read(options);
  } else if (action == "read-all") {
    return ReadAll(options);
  } else if (action == "delete") {
    return DeleteMessage(options);
  } else {
    output::PrintError("未知操作: " + action);
    PrintHelp();
    return 2;
  }
}

int List(const CommandOptions& options) {
  std::string filter = options.GetOption("filter", "all");
  std::string page_str = options.GetOption("page", "1");
  std::string size_str = options.GetOption("size", "10");
  std::string format = options.format;

  int page = std::stoi(page_str);
  int page_size = std::stoi(size_str);
  if (page < 1) page = 1;
  if (page_size < 1) page_size = 10;

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  auto current_user_info = db.GetUserByUsername(current_user);
  if (!current_user_info || current_user_info->token.empty()) {
    output::PrintError("未找到当前登录用户的 token");
    return 1;
  }

  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法调用 /api/message/list");
    return 1;
  }

  int is_read = -1;
  if (filter == "unread") {
    is_read = 0;
  }

  if (!api.ListMessages(current_user_info->token, current_user, page, page_size, is_read, -1)) {
    output::PrintError("调用后端接口失败: 获取消息列表");
    return 1;
  }

  auto messages = db.GetMessages(current_user, filter);

  int total_messages = static_cast<int>(messages.size());
  int total_pages = (total_messages + page_size - 1) / page_size;
  if (total_pages < 1) total_pages = 1;
  if (page > total_pages) page = total_pages;

  int start_index = (page - 1) * page_size;
  int end_index = std::min(start_index + page_size, total_messages);

  std::cout << std::endl;
  if (filter == "unread") {
    std::cout << "未读消息 (共 " << total_messages << " 条)" << std::endl;
  } else {
    std::cout << "消息列表 (共 " << total_messages << " 条)" << std::endl;
  }

  if (messages.empty()) {
    output::PrintInfo("暂无消息。");
    return 0;
  }

  TablePrinter table;
  table.SetHeaders({"#", "消息编码", "状态", "内容", "时间"});

  for (int i = start_index; i < end_index; ++i) {
    const auto& msg = messages[i];
    std::string status = msg.read ? "已读" : "未读";
    table.AddRow({std::to_string(i + 1), msg.message_code, status, msg.content, msg.created_at});
  }

  if (format == "json") {
    table.PrintJson();
  } else {
    table.Print();
  }

  std::cout << std::endl;
  std::cout << "页码: " << page << "/" << total_pages << std::endl;

  return 0;
}

int Show(const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);

  if (message_code.empty()) {
    output::PrintError("请提供消息编码");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  auto message = db.GetMessageByCode(current_user, message_code);
  if (!message) {
    output::PrintError("未找到消息: " + message_code);
    return 5;
  }

  std::cout << std::endl;
  std::cout << "消息详情" << std::endl;

  std::string event = "-";
  std::string encrypted_domain_pri_key;
  if (!message->extra_info.empty()) {
    auto extra_obj = json_helper::ParseJsonObject(message->extra_info);
    auto event_it = extra_obj.find("event");
    if (event_it != extra_obj.end() && !event_it->second.empty()) {
      event = event_it->second;
    }
    auto key_it = extra_obj.find("encryptedDomainPriKey");
    if (key_it != extra_obj.end()) {
      encrypted_domain_pri_key = key_it->second;
    }
  }

  std::vector<std::pair<std::string, std::string>> items = {
      {"消息编码", message->message_code}, {"事件", event}, {"内容", message->content}};
  if (event == "MSG_CREATE_INSTANCE_PASS") {
    items.push_back(
        {"转发私钥", encrypted_domain_pri_key.empty() ? "-" : encrypted_domain_pri_key});
  }
  items.push_back({"时间", message->created_at});
  output::PrintDetailBox("消息详情", items);

  // Mark as read after viewing
  if (!message->read) {
    // Direct API call
    auto& api = api_client::Client::Instance();
    if (api.Enabled()) {
      std::string token;
      auto current_user_info = db.GetUserByUsername(auth_commands::GetCurrentUser());
      if (current_user_info) {
        token = current_user_info->token;
      }
      if (token.empty() || message->message_code.empty()) {
        output::PrintError("缺少token或messageCode，无法调用 /api/message/update");
        return 1;
      }
      if (!api.UpdateMessage(token, message->message_code, 1, -1)) {
        output::PrintError("调用后端接口失败: 标记消息已读");
        return 1;
      }
    }

    std::string message_id = std::to_string(message->id);
    if (!db.MarkMessageAsRead(message_id)) {
      output::PrintError("标记消息失败");
      return 1;
    }

    auto& sync_mgr = SyncManager::GetInstance();
    sync_mgr.SetAccount(current_user);

    std::stringstream payload;
    payload << "{\"id\":\"" << json_helper::EscapeJsonString(message_id) << "\",\"read\":1}";
    sync_mgr.EnqueueMutation("message", message_id, "upsert", payload.str());

#if ENABLE_SYNC_API
    sync_mgr.StartSync();
#endif
  }

  return 0;
}

int Read(const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);

  if (message_code.empty()) {
    output::PrintError("请提供消息编码");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  auto message = db.GetMessageByCode(current_user, message_code);
  if (!message) {
    output::PrintError("未找到消息: " + message_code);
    return 5;
  }

  if (message->read) {
    output::PrintInfo("消息 \"" + message_code + "\" 已经是已读状态。");
    return 0;
  }

  // Direct API call
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    std::string token;
    auto current_user_info = db.GetUserByUsername(auth_commands::GetCurrentUser());
    if (current_user_info) {
      token = current_user_info->token;
    }
    if (token.empty() || message->message_code.empty()) {
      output::PrintError("缺少token或messageCode，无法调用 /api/message/update");
      return 1;
    }
    if (!api.UpdateMessage(token, message->message_code, 1, -1)) {
      output::PrintError("调用后端接口失败: 标记消息已读");
      return 1;
    }
  }

  std::string message_id = std::to_string(message->id);
  if (!db.MarkMessageAsRead(message_id)) {
    output::PrintError("标记消息失败");
    return 1;
  }

  auto& sync_mgr = SyncManager::GetInstance();
  sync_mgr.SetAccount(current_user);

  std::stringstream payload;
  payload << "{\"id\":\"" << json_helper::EscapeJsonString(message_id) << "\",\"read\":1}";
  sync_mgr.EnqueueMutation("message", message_id, "upsert", payload.str());

#if ENABLE_SYNC_API
  sync_mgr.StartSync();
#endif

  std::cout << std::endl;
  output::PrintSuccess("消息 \"" + message_code + "\" 已标记为已读。");

  return 0;
}

int ReadAll(const CommandOptions& options) {
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  auto messages = db.GetMessages(current_user, "all");

  // Direct API calls
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    std::string token;
    auto current_user_info = db.GetUserByUsername(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    for (const auto& msg : messages) {
      if (!msg.read) {
        if (token.empty() || msg.message_code.empty()) {
          output::PrintError("缺少token或messageCode，无法调用 /api/message/update " +
                             std::to_string(msg.id));
          return 1;
        }
        if (!api.UpdateMessage(token, msg.message_code, 1, -1)) {
          output::PrintError("调用后端接口失败: 标记消息已读 " + std::to_string(msg.id));
          return 1;
        }
      }
    }
  }

  int count = db.MarkAllMessagesAsRead(current_user);

  auto& sync_mgr = SyncManager::GetInstance();
  sync_mgr.SetAccount(current_user);

  for (const auto& msg : messages) {
    if (!msg.read) {
      std::stringstream payload;
      payload << "{\"id\":\"" << json_helper::EscapeJsonString(std::to_string(msg.id))
              << "\",\"read\":1}";
      sync_mgr.EnqueueMutation("message", std::to_string(msg.id), "upsert", payload.str());
    }
  }

#if ENABLE_SYNC_API
  sync_mgr.StartSync();
#endif

  std::cout << std::endl;
  output::PrintSuccess("已将所有消息标记为已读。(共 " + std::to_string(count) + " 条)");

  return 0;
}

int DeleteMessage(const CommandOptions& options) {
  std::string message_code = options.GetPositionalArg(0);
  bool force = options.force;

  if (message_code.empty()) {
    output::PrintError("请提供消息编码");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  auto message = db.GetMessageByCode(current_user, message_code);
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

  // Direct API call: mark deleted on backend
  {
    auto& api = api_client::Client::Instance();
    if (api.Enabled()) {
      std::string token;
      auto current_user_info = db.GetUserByUsername(current_user);
      if (current_user_info) {
        token = current_user_info->token;
      }
      if (token.empty() || message->message_code.empty()) {
        output::PrintError("缺少token或messageCode，无法调用 /api/message/update");
        return 1;
      }
      if (!api.UpdateMessage(token, message->message_code, -1, 1)) {
        output::PrintError("调用后端接口失败: 删除消息");
        return 1;
      }
    }
  }

  std::string message_id = std::to_string(message->id);
  if (!db.DeleteMessage(message_id)) {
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
  std::cout << "  list     查看消息列表" << std::endl;
  std::cout << "  show     查看消息详情" << std::endl;
  std::cout << "  read     标记消息为已读" << std::endl;
  std::cout << "  read-all 标记所有消息为已读" << std::endl;
  std::cout << "  delete   删除消息" << std::endl;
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
  if (action == "list") {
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
  } else if (action == "show") {
    std::cout << "查看消息详情 (dv message show)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv message show <消息编码>" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv message show M17726119432052285" << std::endl;
  } else if (action == "read") {
    std::cout << "标记消息为已读 (dv message read)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv message read <消息编码>" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv message read M17726119432052285" << std::endl;
  } else if (action == "read-all") {
    std::cout << "标记所有消息为已读 (dv message read-all)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv message read-all" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv message read-all" << std::endl;
  } else if (action == "delete") {
    std::cout << "删除消息 (dv message delete)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv message delete <消息编码> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --force  跳过确认提示" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv message delete M17726119432052285" << std::endl;
    std::cout << "  dv message delete M17726119432052285 --force" << std::endl;
  } else {
    PrintHelp();
  }
}

}  // namespace message_commands
