#include "AuthCommands.h"
#include "../db/Database.h"
#include "../utils/TablePrinter.h"
#include "../utils/Utils.h"
#include <iostream>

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
    } else if (action == "register") {
        return registerUser(options);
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
    std::string username = options.getOption("u", options.getOption("username"));
    std::string password = options.getOption("p", options.getOption("password"));
    bool passwordProvided = options.hasOption("p") || options.hasOption("password");
    if (passwordProvided && password == "true") {
        // "-p" provided without value; treat as not provided so we prompt
        password.clear();
    }
    
    if (username.empty()) {
        Output::printError("请提供用户名 (-u 或 --username)");
        return 2;
    }
    if (password.empty()) {
        password = Utils::readPassword("Enter password: ");
        if (password.empty()) {
            Output::printError("密码不能为空");
            return 2;
        }
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto user = db.loginUser(username, password);
    if (!user) {
        Output::printError("用户名或密码错误");
        return 3;
    }
    
    // Save session
    if (!db.saveSession(username)) {
        Output::printWarning("无法保存登录会话");
    }
    
    std::cout << std::endl;
    Output::printSuccess("登录成功！");
    std::cout << "用户名: " << user->username << std::endl;
    std::cout << "登录时间: " << Utils::getCurrentTimestamp() << std::endl;
    
    return 0;
}

int registerUser(const CommandOptions& options) {
    std::string username = options.getOption("u", options.getOption("username"));
    std::string password = options.getOption("p", options.getOption("password"));
    std::string confirm = options.getOption("confirm");
    
    if (username.empty()) {
        Output::printError("请提供用户名 (-u 或 --username)");
        return 2;
    }
    if (password.empty()) {
        password = Utils::readPassword("Enter password: ");
        if (password.empty()) {
            Output::printError("密码不能为空");
            return 2;
        }
    }
    if (confirm.empty()) {
        confirm = Utils::readPassword("Confirm password: ");
        if (confirm.empty()) {
            Output::printError("确认密码不能为空");
            return 2;
        }
    }
    if (password != confirm) {
        Output::printError("两次输入的密码不一致");
        return 2;
    }
    if (password.length() < 6) {
        Output::printError("密码长度至少为6位");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    if (db.userExists(username)) {
        Output::printError("用户名已存在");
        return 6;
    }
    
    if (!db.registerUser(username, password)) {
        Output::printError("注册失败，请重试");
        return 1;
    }
    
    std::cout << std::endl;
    Output::printSuccess("注册成功！");
    std::cout << "用户名: " << username << std::endl;
    std::cout << "创建时间: " << Utils::getCurrentTimestamp() << std::endl;
    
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
    std::cout << "  register  用户注册" << std::endl;
    std::cout << "  logout    用户登出" << std::endl;
    std::cout << "  whoami    查看当前用户" << std::endl;
    std::cout << std::endl;
    std::cout << "登录选项:" << std::endl;
    std::cout << "  -u, --username <用户名>  用户名 (必填)" << std::endl;
    std::cout << "  -p, --password <密码>    密码 (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "注册选项:" << std::endl;
    std::cout << "  -u, --username <用户名>  用户名 (必填)" << std::endl;
    std::cout << "  -p, --password <密码>    密码 (必填)" << std::endl;
    std::cout << "  --confirm <确认密码>     确认密码 (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv auth login -u admin -p" << std::endl;
    std::cout << "  dv auth register -u newuser -p" << std::endl;
    std::cout << "  dv auth logout" << std::endl;
    std::cout << "  dv auth whoami" << std::endl;
}

void printActionHelp(const std::string& action) {
    if (action == "login") {
        std::cout << "用户登录 (dv auth login)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv auth login [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -u, --username <用户名>  用户名 (必填)" << std::endl;
        std::cout << "  -p, --password           密码 (交互式输入，不显示)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv auth login -u admin -p" << std::endl;
    } else if (action == "register") {
        std::cout << "用户注册 (dv auth register)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv auth register [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -u, --username <用户名>  用户名 (必填)" << std::endl;
        std::cout << "  -p, --password           密码 (交互式输入，不显示)" << std::endl;
        std::cout << "  --confirm                确认密码 (交互式输入，不显示)" << std::endl;
        std::cout << std::endl;
        std::cout << "注意: 密码长度至少为6位。" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv auth register -u newuser -p" << std::endl;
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

} // namespace AuthCommands
