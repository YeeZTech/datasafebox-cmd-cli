#include "AuthCommands.h"
#include "db/Database.h"
#include "net/SyncManager.h"
#include "net/ApiClient.h"
#include "utils/TablePrinter.h"
#include "utils/Utils.h"
#include "utils/JsonHelper.h"
#include <iostream>
#include <algorithm>

namespace AuthCommands {

int execute(const std::string& action, const CommandOptions& options) {
    if (action.empty()) {
        printHelp();
        return 0;
    }
    
    if (options.help) {
        printActionHelp(action);
        return 0;
    }
    
    if (action == "login") {
        return login(options);
    } else if (action == "logout") {
        return logout(options);
    } else if (action == "whoami") {
        return whoami(options);
    } else {
        Output::printError("未知操作: " + action);
        printHelp();
        return 2;
    }
}

int login(const CommandOptions& options) {
    (void)options;
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    std::string currentUser = db.loadSession();
    if (!currentUser.empty()) {
        Output::printInfo("已登录" + currentUser + "，无需重复登录。");
        return 0;
    }

    const std::string authUrl =
        "https://test-sso.dianshudata.com/login/oauth/authorize?client_id=2ca9e76c06266f8be002&response_type=code&redirect_uri=https%3A%2F%2Ftest-account.dianshudata.com%2Fcallback%2F&scope=read&state=https%3A%2F%2Ftest.dianshudata.com%2FcliCallback";
    std::cout << std::endl;
    std::cout << "请在浏览器打开以下链接完成登录:" << std::endl;
    std::cout << authUrl << std::endl;

    std::string authCode = Utils::readPassword("输入授权码: ");
    if (authCode.empty()) {
        Output::printError("授权码不能为空");
        return 2;
    }

    auto& api = ApiClient::Client::instance();
    if (!api.enabled()) {
        Output::printError("后端接口未启用，无法完成授权登录");
        return 1;
    }

    auto loginResult = api.userLogin(authCode);
    if (!loginResult.ok || loginResult.token.empty()) {
        std::string err = loginResult.error.empty() ? "调用 /api/user/login/callback 失败" : ("调用 /api/user/login/callback 失败: " + loginResult.error);
        Output::printError(err);
        return 1;
    }

    User profile;
    auto infoResult = api.userInfo(loginResult.token);
    if (infoResult.ok) {
        profile.userCode = infoResult.info.userCode;
        profile.userName = infoResult.info.userName;
        profile.casdoorName = infoResult.info.casdoorName;
        profile.phone = infoResult.info.phone;
        profile.email = infoResult.info.email;
        profile.avatar = infoResult.info.avatar;
        profile.lastLoginTime = infoResult.info.lastLoginTime;
        profile.isSetPassword = infoResult.info.isSetPassword;
    } else {
        Output::printError("获取用户信息失败: " + infoResult.error);
        return 1;
    }

    std::string username = profile.userName;
    if (username.empty()) {
        Output::printError("后端返回 userName 为空，无法完成登录");
        return 1;
    }

    if (!db.userExists(username)) {
        if (!db.registerUser(username, "__oauth__")) {
            Output::printError("初始化本地用户失败: " + username);
            return 1;
        }
    }

    auto user = db.getUserByUsername(username);
    if (!user) {
        Output::printError("获取本地用户失败: " + username);
        return 1;
    }

    if (!db.updateUserTokens(user->id, loginResult.token, loginResult.refreshToken)) {
        Output::printWarning("无法保存token信息");
    }

    std::string searchName = profile.casdoorName.empty() ? profile.userName : profile.casdoorName;
    auto searchResult = api.userSearch(loginResult.token, searchName);
    if (searchResult.ok && searchResult.info.exist) {
        if (profile.userCode.empty()) profile.userCode = searchResult.info.userCode;
        profile.casdoorId = searchResult.info.casdoorId;
        if (!searchResult.info.casdoorName.empty()) {
            profile.casdoorName = searchResult.info.casdoorName;
        }
    } else if (!searchResult.ok) {
        Output::printError("用户搜索失败: " + searchResult.error);
        return 1;
    }

    if (!db.updateUserInfo(user->id, profile)) {
        Output::printWarning("无法保存用户信息");
    }

    // Save session after remote login
    if (!db.saveSession(username)) {
        Output::printWarning("无法保存登录会话");
    }

    std::cout << std::endl;
    Output::printSuccess("登录成功！");
    std::cout << "用户名: " << user->username << std::endl;
    std::cout << "登录时间: " << Utils::getCurrentTimestamp() << std::endl;

    // Trigger sync after login
    triggerSync(username);

    return 0;
}

int logout(const CommandOptions& options) {
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    std::string currentUser = db.loadSession();
    if (currentUser.empty()) {
        Output::printInfo("当前未登录。");
        return 0;
    }

    auto user = db.getUserByUsername(currentUser);
    if (user && !user->token.empty()) {
        auto& api = ApiClient::Client::instance();
        if (api.enabled()) {
            if (!api.userLogout(user->token)) {
                Output::printError("调用 /api/user/logout 失败");
                return 1;
            }
        }
        db.updateUserTokens(user->id, "", "");
    }

    db.clearSession();
    
    std::cout << std::endl;
    Output::printSuccess("已退出登录。");
    
    return 0;
}

int whoami(const CommandOptions& options) {
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    std::string currentUser = db.loadSession();
    if (currentUser.empty()) {
        Output::printInfo("当前未登录。请使用 'dv auth login' 登录。");
        return 0;
    }
    
    std::cout << std::endl;
    std::cout << "当前用户: " << currentUser << std::endl;
    std::cout << "登录时间: " << Utils::getCurrentTimestamp() << std::endl;
    
    return 0;
}

bool isLoggedIn() {
    Database& db = Database::getInstance();
    if (!db.open()) return false;
    
    std::string currentUser = db.loadSession();
    return !currentUser.empty();
}

std::string getCurrentUser() {
    Database& db = Database::getInstance();
    if (!db.open()) return "";
    
    return db.loadSession();
}

void printHelp() {
    std::cout << "用户认证命令 (dv auth)" << std::endl;
    std::cout << std::endl;
    std::cout << "操作:" << std::endl;
    std::cout << "  login     用户登录" << std::endl;
    std::cout << "  logout    用户登出" << std::endl;
    std::cout << "  whoami    查看当前用户" << std::endl;
    std::cout << std::endl;
    std::cout << "登录选项:" << std::endl;
    std::cout << "  无（命令将输出三方登录链接，并要求输入授权码）" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv auth login" << std::endl;
    std::cout << "  dv auth logout" << std::endl;
    std::cout << "  dv auth whoami" << std::endl;
}

void printActionHelp(const std::string& action) {
    if (action == "login") {
        std::cout << "用户登录 (dv auth login)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv auth login" << std::endl;
        std::cout << std::endl;
        std::cout << "说明:" << std::endl;
        std::cout << "  执行后会输出三方登录链接，请在浏览器登录后将授权码输入命令行。" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv auth login" << std::endl;
    } else if (action == "logout") {
        std::cout << "用户登出 (dv auth logout)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv auth logout" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv auth logout" << std::endl;
    } else if (action == "whoami") {
        std::cout << "查看当前用户 (dv auth whoami)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv auth whoami" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv auth whoami" << std::endl;
    } else {
        printHelp();
    }
}

void applyRemoteChange(const std::string& entityType,
                       const std::string& entityId,
                       const std::string& op,
                       const std::map<std::string, std::string>& payload) {
    Database& db = Database::getInstance();
    if (!db.open()) return;
    
    if (entityType == "domain") {
        std::string pubKey = entityId;
        if (pubKey.empty()) {
            auto it = payload.find("pubKey");
            if (it != payload.end()) pubKey = it->second;
            if (pubKey.empty()) {
                it = payload.find("publicKey");
                if (it != payload.end()) pubKey = it->second;
            }
        }
        if (pubKey.empty()) return;
        
        if (op == "delete") {
            db.removeDomain(pubKey);
            return;
        }
        
        // Upsert domain
        Domain domain;
        domain.publicKey = pubKey;
        auto getField = [&payload](const std::string& key) -> std::string {
            auto it = payload.find(key);
            return it != payload.end() ? it->second : "";
        };
        {
            std::string idStr = getField("id");
            try { domain.id = idStr.empty() ? 0 : std::stoll(idStr); } catch (...) { domain.id = 0; }
        }
        domain.domainCode = getField("domainCode");
        domain.name = getField("name");
        domain.creator = getField("creator");
        domain.status = getField("status");
        domain.payer = getField("payer");
        domain.description = getField("description");
        domain.createdAt = getField("createdAt");
        domain.updatedAt = getField("updatedAt");
        
        auto existing = db.getDomain(pubKey);
        if (existing) {
            // Preserve local fields not in payload
            if (domain.name.empty()) domain.name = existing->name;
            if (domain.creator.empty()) domain.creator = existing->creator;
            if (domain.status.empty()) domain.status = existing->status;
            if (domain.privateKey.empty()) domain.privateKey = existing->privateKey;
            domain.visibleUsers = existing->visibleUsers;
            domain.domainInstances = existing->domainInstances;
            db.updateDomain(pubKey, domain);
        } else {
            if (domain.status.empty()) domain.status = "运行中";
            db.addDomain(domain);
        }
        return;
    }
    
    if (entityType == "domain_instance") {
        std::string id = entityId;
        if (id.empty()) {
            auto it = payload.find("id");
            if (it != payload.end()) id = it->second;
        }
        if (id.empty()) return;
        
        if (op == "delete") {
            db.deleteInstance(id);
            return;
        }
        
        DomainInstance instance;
        try { instance.id = id.empty() ? 0 : std::stoll(id); } catch (...) { instance.id = 0; }
        auto getField = [&payload](const std::string& key) -> std::string {
            auto it = payload.find(key);
            return it != payload.end() ? it->second : "";
        };
        instance.domainPubKey = getField("pubKey");
        if (instance.domainPubKey.empty()) instance.domainPubKey = getField("publicKey");
        instance.instanceCode = getField("instanceCode");
        instance.name = getField("name");
        instance.creator = getField("creator");
        instance.status = getField("status");
        instance.diskPartition = getField("diskPartition");
        instance.createdAt = getField("createdAt");
        instance.duration = getField("duration");
        instance.volumnId = getField("volumnId");
        instance.authFile = getField("authFile");
        instance.acl = getField("acl");
        instance.extra = getField("extra");
        
        std::string volumnSizeStr = getField("volumnSize");
        if (!volumnSizeStr.empty()) {
            try { instance.volumnSize = std::stoll(volumnSizeStr); } catch (...) {}
        }
        
        // Parse whitelist from acl if present
        if (!instance.acl.empty()) {
            auto items = JsonHelper::parseJsonArray(instance.acl);
            for (const auto& item : items) {
                auto it = item.find("file_path");
                if (it != item.end() && !it->second.empty()) {
                    instance.whitelist.push_back(it->second);
                }
            }
        }
        
        auto existing = db.getDomainInstance(id);
        if (existing) {
            if (instance.domainPubKey.empty()) instance.domainPubKey = existing->domainPubKey;
            if (instance.name.empty()) instance.name = existing->name;
            if (instance.status.empty()) instance.status = existing->status;
        }
        
        db.saveDomainInstance(instance);
        return;
    }
    
    if (entityType == "visible_user") {
        auto getField = [&payload](const std::string& key) -> std::string {
            auto it = payload.find(key);
            return it != payload.end() ? it->second : "";
        };
        std::string publicKey = getField("publicKey");
        if (publicKey.empty()) publicKey = getField("pubKey");
        std::string account = getField("account");
        if (publicKey.empty() || account.empty()) return;
        
        auto domain = db.getDomain(publicKey);
        if (!domain) return;
        
        if (op == "delete") {
            auto& users = domain->visibleUsers;
            users.erase(std::remove_if(users.begin(), users.end(),
                [&account](const VisibleUser& u) { return u.account == account; }), users.end());
        } else {
            bool found = false;
            for (auto& u : domain->visibleUsers) {
                if (u.account == account) {
                    u.name = getField("name");
                    if (u.name.empty()) u.name = account;
                    u.userCode = getField("userCode");
                    u.casdoorId = getField("casdoorId");
                    u.casdoorName = getField("casdoorName");
                    found = true;
                    break;
                }
            }
            if (!found) {
                VisibleUser vu;
                vu.publicKey = publicKey;
                vu.account = account;
                vu.name = getField("name");
                if (vu.name.empty()) vu.name = account;
                vu.userCode = getField("userCode");
                vu.casdoorId = getField("casdoorId");
                vu.casdoorName = getField("casdoorName");
                domain->visibleUsers.push_back(vu);
            }
        }
        db.updateDomain(publicKey, *domain);
        return;
    }
    
    if (entityType == "export_audit") {
        std::string id = entityId;
        if (id.empty()) {
            auto it = payload.find("id");
            if (it != payload.end()) id = it->second;
        }
        if (id.empty()) return;
        
        auto getField = [&payload](const std::string& key) -> std::string {
            auto it = payload.find(key);
            return it != payload.end() ? it->second : "";
        };
        
        ExporAudit audit;
        try { audit.id = id.empty() ? 0 : std::stoll(id); } catch (...) { audit.id = 0; }
        audit.applyCode = getField("applyCode");
        std::string applyTypeStr = getField("applyType");
        if (!applyTypeStr.empty()) {
            try { audit.applyType = std::stoi(applyTypeStr); } catch (...) {}
        }
        audit.instanceId = getField("instanceId");
        audit.publicKey = getField("publicKey");
        if (audit.publicKey.empty()) audit.publicKey = getField("pubKey");
        audit.applicant = getField("applicant");
        audit.status = getField("status");
        audit.applyTime = getField("applyTime");
        audit.reason = getField("reason");
        
        std::string fileCountStr = getField("fileCount");
        if (!fileCountStr.empty()) {
            try { audit.fileCount = std::stoi(fileCountStr); } catch (...) {}
        }
        std::string totalSizeStr = getField("totalFileSize");
        if (!totalSizeStr.empty()) {
            try { audit.totalFileSize = std::stoll(totalSizeStr); } catch (...) {}
        }
        
        std::string filePathsStr = getField("filePaths");
        if (!filePathsStr.empty()) {
            audit.fileItems = JsonHelper::jsonArrayToFileItems(filePathsStr);
        }
        
        auto existing = db.getExporAudit(id);
        if (existing) {
            db.updateExporAuditStatus(id, audit.status);
        } else {
            db.createExporAudit(audit);
        }
        return;
    }
    
    if (entityType == "message") {
        std::string id = entityId;
        if (id.empty()) {
            auto it = payload.find("id");
            if (it != payload.end()) id = it->second;
        }
        if (id.empty()) return;
        
        if (op == "delete") {
            db.deleteMessage(id);
            return;
        }
        
        auto getField = [&payload](const std::string& key) -> std::string {
            auto it = payload.find(key);
            return it != payload.end() ? it->second : "";
        };
        
        Message msg;
        try { msg.id = id.empty() ? 0 : std::stoll(id); } catch (...) { msg.id = 0; }
        msg.recipient = getField("recipient");
        msg.messageCode = getField("messageCode");
        msg.content = getField("content");
        {
            std::string typeStr = getField("type");
            int typeVal = 0;
            if (!typeStr.empty()) {
                try {
                    typeVal = std::stoi(typeStr);
                } catch (...) {
                    typeVal = 0;
                }
            }
            msg.type = typeVal;
        }
        msg.time = getField("time");
        std::string readStr = getField("read");
        msg.read = (readStr == "1" || readStr == "true");
        
        auto existing = db.getMessage(id);
        if (!existing) {
            db.addMessage(msg);
        } else if (!existing->read && msg.read) {
            db.markMessageAsRead(id);
        }
        return;
    }
}

void triggerSync(const std::string& username) {
    auto& api = ApiClient::Client::instance();
    if (!api.enabled()) {
        return;
    }
    
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(username);
    syncMgr.setApplyChangeCallback(applyRemoteChange);
    
#if ENABLE_SYNC_API
    if (syncMgr.startSync()) {
        Output::printInfo("数据同步完成");
    }
#endif
}

} // namespace AuthCommands
