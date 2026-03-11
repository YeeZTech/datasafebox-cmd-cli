#include "MessageCommands.h"
#include "AuthCommands.h"
#include "db/Database.h"
#include "utils/TablePrinter.h"
#include "utils/Utils.h"
#include "utils/JsonHelper.h"
#include "net/ApiClient.h"
#include "net/SyncManager.h"
#include <iostream>
#include <sstream>

namespace MessageCommands {

int execute(const std::string& action, const CommandOptions& options) {
    if (action.empty()) {
        printHelp();
        return 0;
    }
    
    if (options.help) {
        printActionHelp(action);
        return 0;
    }
    
    if (!AuthCommands::isLoggedIn()) {
        Output::printError("请先登录。使用 'dv auth login' 登录。");
        return 3;
    }
    
    if (action == "list") {
        return list(options);
    } else if (action == "show") {
        return show(options);
    } else if (action == "read") {
        return read(options);
    } else if (action == "read-all") {
        return readAll(options);
    } else if (action == "delete") {
        return deleteMessage(options);
    } else {
        Output::printError("未知操作: " + action);
        printHelp();
        return 2;
    }
}

int list(const CommandOptions& options) {
    std::string filter = options.getOption("filter", "all");
    std::string pageStr = options.getOption("page", "1");
    std::string sizeStr = options.getOption("size", "10");
    std::string format = options.format;
    bool fetch = options.hasOption("fetch");
    
    int page = std::stoi(pageStr);
    int pageSize = std::stoi(sizeStr);
    if (page < 1) page = 1;
    if (pageSize < 1) pageSize = 10;
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    std::string currentUser = AuthCommands::getCurrentUser();
    if (fetch) {
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (!currentUserInfo || currentUserInfo->token.empty()) {
            Output::printError("未找到当前登录用户的 token");
            return 1;
        }

        auto& api = ApiClient::Client::instance();
        if (!api.enabled()) {
            Output::printError("后端接口未启用，无法调用 /api/message/list");
            return 1;
        }

        int isRead = -1;
        if (filter == "unread") {
            isRead = 0;
        }

        if (!api.listMessages(currentUserInfo->token, currentUser, page, pageSize, isRead, -1)) {
            Output::printError("调用后端接口失败: 获取消息列表");
            return 1;
        }
    }

    auto messages = db.getMessages(currentUser, filter);

    int totalMessages = static_cast<int>(messages.size());
    int totalPages = (totalMessages + pageSize - 1) / pageSize;
    if (totalPages < 1) totalPages = 1;
    if (page > totalPages) page = totalPages;

    int startIndex = (page - 1) * pageSize;
    int endIndex = std::min(startIndex + pageSize, totalMessages);

    std::cout << std::endl;
    if (filter == "unread") {
        std::cout << "未读消息 (共 " << totalMessages << " 条)" << std::endl;
    } else {
        std::cout << "消息列表 (共 " << totalMessages << " 条)" << std::endl;
    }

    if (messages.empty()) {
        Output::printInfo("暂无消息。");
        return 0;
    }

    TablePrinter table;
    table.setHeaders({"#", "消息编码", "状态", "内容", "时间"});

    for (int i = startIndex; i < endIndex; ++i) {
        const auto& msg = messages[i];
        std::string status = msg.read ? "已读" : "未读";
        table.addRow({
            std::to_string(i + 1),
            msg.messageCode,
            status,
            msg.content,
            msg.createdAt
        });
    }

    if (format == "json") {
        table.printJson();
    } else {
        table.print();
    }

    std::cout << std::endl;
    std::cout << "页码: " << page << "/" << totalPages << std::endl;

    return 0;
}

int show(const CommandOptions& options) {
    std::string messageCode = options.getPositionalArg(0);
    
    if (messageCode.empty()) {
        Output::printError("请提供消息编码");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    std::string currentUser = AuthCommands::getCurrentUser();
    auto message = db.getMessageByCode(currentUser, messageCode);
    if (!message) {
        Output::printError("未找到消息: " + messageCode);
        return 5;
    }
    
    std::cout << std::endl;
    std::cout << "消息详情" << std::endl;

    std::string event = "-";
    std::string encryptedDomainPriKey;
    if (!message->extraInfo.empty()) {
        auto extraObj = JsonHelper::parseJsonObject(message->extraInfo);
        auto eventIt = extraObj.find("event");
        if (eventIt != extraObj.end() && !eventIt->second.empty()) {
            event = eventIt->second;
        }
        auto keyIt = extraObj.find("encryptedDomainPriKey");
        if (keyIt != extraObj.end()) {
            encryptedDomainPriKey = keyIt->second;
        }
    }

    std::vector<std::pair<std::string, std::string>> items = {
        {"消息编码", message->messageCode},
        {"事件", event},
        {"内容", message->content}
    };
    if (event == "MSG_CREATE_INSTANCE_PASS") {
        items.push_back({"转发私钥", encryptedDomainPriKey.empty() ? "-" : encryptedDomainPriKey});
    }
    items.push_back({"时间", message->createdAt});
    Output::printDetailBox("消息详情", items);
    
    // Mark as read after viewing
    if (!message->read) {
        // Direct API call
        auto& api = ApiClient::Client::instance();
        if (api.enabled()) {
            std::string token;
            auto currentUserInfo = db.getUserByUsername(AuthCommands::getCurrentUser());
            if (currentUserInfo) {
                token = currentUserInfo->token;
            }
            if (token.empty() || message->messageCode.empty()) {
                Output::printError("缺少token或messageCode，无法调用 /api/message/update");
                return 1;
            }
            if (!api.updateMessage(token, message->messageCode, 1, -1)) {
                Output::printError("调用后端接口失败: 标记消息已读");
                return 1;
            }
        }

        std::string messageId = std::to_string(message->id);
        if (!db.markMessageAsRead(messageId)) {
            Output::printError("标记消息失败");
            return 1;
        }
        
        auto& syncMgr = SyncManager::getInstance();
        syncMgr.setAccount(currentUser);
        
        std::stringstream payload;
        payload << "{\"id\":\"" << JsonHelper::escapeJsonString(messageId) << "\",\"read\":1}";
        syncMgr.enqueueMutation("message", messageId, "upsert", payload.str());

#if ENABLE_SYNC_API
        syncMgr.startSync();
#endif
    }
    
    return 0;
}

int read(const CommandOptions& options) {
    std::string messageCode = options.getPositionalArg(0);
    
    if (messageCode.empty()) {
        Output::printError("请提供消息编码");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    auto message = db.getMessageByCode(currentUser, messageCode);
    if (!message) {
        Output::printError("未找到消息: " + messageCode);
        return 5;
    }
    
    if (message->read) {
        Output::printInfo("消息 \"" + messageCode + "\" 已经是已读状态。");
        return 0;
    }
    
    // Direct API call
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(AuthCommands::getCurrentUser());
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
        if (token.empty() || message->messageCode.empty()) {
            Output::printError("缺少token或messageCode，无法调用 /api/message/update");
            return 1;
        }
        if (!api.updateMessage(token, message->messageCode, 1, -1)) {
            Output::printError("调用后端接口失败: 标记消息已读");
            return 1;
        }
    }

    std::string messageId = std::to_string(message->id);
    if (!db.markMessageAsRead(messageId)) {
        Output::printError("标记消息失败");
        return 1;
    }

    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream payload;
    payload << "{\"id\":\"" << JsonHelper::escapeJsonString(messageId) << "\",\"read\":1}";
    syncMgr.enqueueMutation("message", messageId, "upsert", payload.str());

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::cout << std::endl;
    Output::printSuccess("消息 \"" + messageCode + "\" 已标记为已读。");
    
    return 0;
}

int readAll(const CommandOptions& options) {
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    std::string currentUser = AuthCommands::getCurrentUser();
    auto messages = db.getMessages(currentUser, "all");

    // Direct API calls
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
        for (const auto& msg : messages) {
            if (!msg.read) {
                if (token.empty() || msg.messageCode.empty()) {
                    Output::printError("缺少token或messageCode，无法调用 /api/message/update " + std::to_string(msg.id));
                    return 1;
                }
                if (!api.updateMessage(token, msg.messageCode, 1, -1)) {
                    Output::printError("调用后端接口失败: 标记消息已读 " + std::to_string(msg.id));
                    return 1;
                }
            }
        }
    }

    int count = db.markAllMessagesAsRead(currentUser);

    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    for (const auto& msg : messages) {
        if (!msg.read) {
            std::stringstream payload;
            payload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(msg.id)) << "\",\"read\":1}";
            syncMgr.enqueueMutation("message", std::to_string(msg.id), "upsert", payload.str());
        }
    }

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::cout << std::endl;
    Output::printSuccess("已将所有消息标记为已读。(共 " + std::to_string(count) + " 条)");
    
    return 0;
}

int deleteMessage(const CommandOptions& options) {
    std::string messageCode = options.getPositionalArg(0);
    bool force = options.force;
    
    if (messageCode.empty()) {
        Output::printError("请提供消息编码");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    auto message = db.getMessageByCode(currentUser, messageCode);
    if (!message) {
        Output::printError("未找到消息: " + messageCode);
        return 5;
    }
    
    if (!force) {
        if (!Output::confirm("确认删除消息 \"" + messageCode + "\"？", false)) {
            Output::printInfo("操作已取消。");
            return 0;
        }
    }
    
    // Direct API call: mark deleted on backend
    {
        auto& api = ApiClient::Client::instance();
        if (api.enabled()) {
            std::string token;
            auto currentUserInfo = db.getUserByUsername(currentUser);
            if (currentUserInfo) {
                token = currentUserInfo->token;
            }
            if (token.empty() || message->messageCode.empty()) {
                Output::printError("缺少token或messageCode，无法调用 /api/message/update");
                return 1;
            }
            if (!api.updateMessage(token, message->messageCode, -1, 1)) {
                Output::printError("调用后端接口失败: 删除消息");
                return 1;
            }
        }
    }

    std::string messageId = std::to_string(message->id);
    if (!db.deleteMessage(messageId)) {
        Output::printError("删除消息失败");
        return 1;
    }
    
    std::cout << std::endl;
    Output::printSuccess("消息 \"" + messageCode + "\" 已删除。");
    
    return 0;
}

void printHelp() {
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
    std::cout << "  --fetch          从后端拉取并回写本地缓存" << std::endl;
    std::cout << std::endl;
    std::cout << "delete 选项:" << std::endl;
    std::cout << "  --force  跳过确认" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv message list" << std::endl;
    std::cout << "  dv message list --fetch" << std::endl;
    std::cout << "  dv message list --filter unread" << std::endl;
    std::cout << "  dv message show msg_001" << std::endl;
    std::cout << "  dv message read msg_001" << std::endl;
    std::cout << "  dv message read-all" << std::endl;
    std::cout << "  dv message delete msg_001" << std::endl;
}

void printActionHelp(const std::string& action) {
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
        std::cout << "  --fetch          从后端拉取并回写本地缓存" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv message list" << std::endl;
        std::cout << "  dv message list --fetch" << std::endl;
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
        printHelp();
    }
}

} // namespace MessageCommands
