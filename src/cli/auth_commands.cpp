#include "auth_commands.h"
#include <algorithm>
#include <iostream>

#include "db/database.h"
#include "net/api_client.h"
#include "net/sync_manager.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace auth_commands {

int Execute(const std::string& action, const CommandOptions& options) {
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  if (options.help) {
    PrintActionHelp(action);
    return 0;
  }

  if (action == "login") {
    return Login(options);
  } else if (action == "logout") {
    return Logout(options);
  } else if (action == "whoami") {
    return WhoAmI(options);
  } else {
    output::PrintError("未知操作: " + action);
    PrintHelp();
    return 2;
  }
}

int Login(const CommandOptions& options) {
  (void)options;
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = db.LoadSession();
  if (!current_user.empty()) {
    output::PrintInfo("已登录" + current_user + "，无需重复登录。");
    return 0;
  }

  const std::string AuthUrl =
      "https://test-sso.dianshudata.com/login/oauth/"
      "authorize?client_id=2ca9e76c06266f8be002&response_type=code&redirect_"
      "uri=https%3A%2F%2Ftest-account.dianshudata.com%2Fcallback%2F&scope=read&"
      "state=https%3A%2F%2Ftest.dianshudata.com%2FcliCallback";
  std::cout << std::endl;
  std::cout << "请在浏览器打开以下链接完成登录:" << std::endl;
  std::cout << AuthUrl << std::endl;

  std::string auth_code = utils::ReadPassword("输入授权码: ");
  if (auth_code.empty()) {
    output::PrintError("授权码不能为空");
    return 2;
  }

  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法完成授权登录");
    return 1;
  }

  auto login_result = api.UserLogin(auth_code);
  if (!login_result.ok || login_result.token.empty()) {
    std::string err = login_result.error.empty()
                          ? "调用 /api/user/login/callback 失败"
                          : ("调用 /api/user/login/callback 失败: " + login_result.error);
    output::PrintError(err);
    return 1;
  }

  User profile;
  auto info_result = api.UserInfo(login_result.token);
  if (info_result.ok) {
    profile.username = info_result.info.user_name;
    profile.auth_user_id = info_result.info.auth_user_id;
    profile.auth_user_name = info_result.info.auth_user_name;
    profile.phone = info_result.info.phone;
    profile.email = info_result.info.email;
    profile.avatar = info_result.info.avatar;
    profile.last_login_time = info_result.info.last_login_time;
    profile.is_set_password = info_result.info.is_set_password;
  } else {
    output::PrintError("获取用户信息失败: " + info_result.error);
    return 1;
  }

  std::string username = profile.username;
  if (username.empty()) {
    output::PrintError("后端返回 userName 为空，无法完成登录");
    return 1;
  }

  if (!db.UserExists(username)) {
    if (!db.RegisterUser(username, "__oauth__")) {
      output::PrintError("初始化本地用户失败: " + username);
      return 1;
    }
  }

  auto user = db.GetUserByUsername(username);
  if (!user) {
    output::PrintError("获取本地用户失败: " + username);
    return 1;
  }

  if (!db.UpdateUserTokens(user->id, login_result.token, login_result.refresh_token)) {
    output::PrintWarning("无法保存token信息");
  }

  std::string search_name =
      profile.auth_user_name.empty() ? profile.username : profile.auth_user_name;
  auto search_result = api.UserSearch(login_result.token, search_name);
  if (search_result.ok && search_result.info.exist) {
    if (profile.auth_user_id.empty()) {
      profile.auth_user_id = search_result.info.auth_user_id;
    }
    if (!search_result.info.auth_user_name.empty()) {
      profile.auth_user_name = search_result.info.auth_user_name;
    }
  } else if (!search_result.ok) {
    output::PrintError("用户搜索失败: " + search_result.error);
    return 1;
  }

  if (!db.UpdateUserInfo(user->id, profile)) {
    output::PrintWarning("无法保存用户信息");
  }

  // Save session after remote login
  if (!db.SaveSession(username)) {
    output::PrintWarning("无法保存登录会话");
  }

  std::cout << std::endl;
  output::PrintSuccess("登录成功！");
  std::cout << "用户名: " << user->username << std::endl;
  std::cout << "登录时间: " << utils::GetCurrentTimestamp() << std::endl;

  // Trigger sync after login
  TriggerSync(username);

  return 0;
}

int Logout(const CommandOptions& options) {
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = db.LoadSession();
  if (current_user.empty()) {
    output::PrintInfo("当前未登录。");
    return 0;
  }

  auto user = db.GetUserByUsername(current_user);
  if (user && !user->token.empty()) {
    auto& api = api_client::Client::Instance();
    if (api.Enabled()) {
      if (!api.UserLogout(user->token)) {
        output::PrintError("调用 /api/user/logout 失败");
        return 1;
      }
    }
    db.UpdateUserTokens(user->id, "", "");
  }

  db.ClearSession();

  std::cout << std::endl;
  output::PrintSuccess("已退出登录。");

  return 0;
}

int WhoAmI(const CommandOptions& options) {
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = db.LoadSession();
  if (current_user.empty()) {
    output::PrintInfo("当前未登录。请使用 'dv auth login' 登录。");
    return 0;
  }

  std::cout << std::endl;
  std::cout << "当前用户: " << current_user << std::endl;
  std::cout << "登录时间: " << utils::GetCurrentTimestamp() << std::endl;

  return 0;
}

bool IsLoggedIn() {
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    return false;
  }

  std::string current_user = db.LoadSession();
  return !current_user.empty();
}

std::string GetCurrentUser() {
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    return "";
  }

  return db.LoadSession();
}

void PrintHelp() {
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

void PrintActionHelp(const std::string& action) {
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
    PrintHelp();
  }
}

void ApplyRemoteChange(const std::string& entity_type, const std::string& entity_id,
                       const std::string& op, const std::map<std::string, std::string>& payload) {
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    return;
  }

  if (entity_type == "domain") {
    std::string pub_key = entity_id;
    if (pub_key.empty()) {
      auto it = payload.find("pubKey");
      if (it != payload.end()) {
        pub_key = it->second;
      }
      if (pub_key.empty()) {
        it = payload.find("publicKey");
        if (it != payload.end()) {
          pub_key = it->second;
        }
      }
    }
    if (pub_key.empty()) {
      return;
    }

    if (op == "delete") {
      db.RemoveDomain(pub_key);
      return;
    }

    // Upsert domain
    Domain domain;
    domain.public_key = pub_key;
    auto get_field = [&payload](const std::string& key) -> std::string {
      auto it = payload.find(key);
      return it != payload.end() ? it->second : "";
    };
    {
      std::string id_str = get_field("id");
      try {
        domain.id = id_str.empty() ? 0 : std::stoll(id_str);
      } catch (...) {
        domain.id = 0;
      }
    }
    domain.domain_code = get_field("domainCode");
    domain.name = get_field("name");
    domain.creator = get_field("creator");
    domain.status = get_field("status");
    domain.payer = get_field("payer");
    domain.description = get_field("description");
    domain.created_at = get_field("createdAt");
    domain.updated_at = get_field("updatedAt");

    auto existing = db.GetDomain(pub_key);
    if (existing) {
      // Preserve local fields not in payload
      if (domain.name.empty()) {
        domain.name = existing->name;
      }
      if (domain.creator.empty()) {
        domain.creator = existing->creator;
      }
      if (domain.status.empty()) {
        domain.status = existing->status;
      }
      if (domain.private_key.empty()) {
        domain.private_key = existing->private_key;
      }
      domain.visible_users = existing->visible_users;
      domain.domain_instances = existing->domain_instances;
      db.UpdateDomain(pub_key, domain);
    } else {
      if (domain.status.empty()) {
        domain.status = "运行中";
      }
      db.AddDomain(domain);
    }
    return;
  }

  if (entity_type == "domain_instance") {
    std::string id = entity_id;
    if (id.empty()) {
      auto it = payload.find("id");
      if (it != payload.end()) {
        id = it->second;
      }
    }
    if (id.empty()) {
      return;
    }

    if (op == "delete") {
      db.DeleteInstance(id);
      return;
    }

    DomainInstance instance;
    try {
      instance.id = id.empty() ? 0 : std::stoll(id);
    } catch (...) {
      instance.id = 0;
    }
    auto get_field = [&payload](const std::string& key) -> std::string {
      auto it = payload.find(key);
      return it != payload.end() ? it->second : "";
    };
    instance.domain_public_key = get_field("pubKey");
    if (instance.domain_public_key.empty()) {
      instance.domain_public_key = get_field("publicKey");
    }
    instance.instance_code = get_field("instanceCode");
    instance.name = get_field("name");
    instance.creator = get_field("creator");
    instance.status = get_field("status");
    instance.disk_partition = get_field("diskPartition");
    instance.created_at = get_field("createdAt");
    instance.duration = get_field("duration");
    instance.volume_id = get_field("volumnId");
    instance.auth_file = get_field("authFile");
    instance.acl = get_field("acl");
    instance.extra = get_field("extra");

    std::string volume_size_str = get_field("volumnSize");
    if (!volume_size_str.empty()) {
      try {
        instance.volume_size = std::stoll(volume_size_str);
      } catch (...) {
      }
    }

    // Parse whitelist from acl if present
    if (!instance.acl.empty()) {
      auto items = json_helper::ParseJsonArray(instance.acl);
      for (const auto& item : items) {
        auto it = item.find("file_path");
        if (it != item.end() && !it->second.empty()) {
          instance.whitelist.push_back(it->second);
        }
      }
    }

    auto existing = db.GetDomainInstance(id);
    if (existing) {
      if (instance.domain_public_key.empty()) {
        instance.domain_public_key = existing->domain_public_key;
      }
      if (instance.name.empty()) {
        instance.name = existing->name;
      }
      if (instance.status.empty()) {
        instance.status = existing->status;
      }
    }

    db.SaveDomainInstance(instance);
    return;
  }

  if (entity_type == "visible_user") {
    auto get_field = [&payload](const std::string& key) -> std::string {
      auto it = payload.find(key);
      return it != payload.end() ? it->second : "";
    };
    std::string public_key = get_field("publicKey");
    if (public_key.empty()) {
      public_key = get_field("pubKey");
    }
    std::string account = get_field("account");
    if (public_key.empty() || account.empty()) {
      return;
    }

    auto domain = db.GetDomain(public_key);
    if (!domain) {
      return;
    }

    if (op == "delete") {
      auto& users = domain->visible_users;
      users.erase(std::remove_if(users.begin(), users.end(),
                                 [&account](const VisibleUser& u) { return u.account == account; }),
                  users.end());
    } else {
      bool found = false;
      for (auto& u : domain->visible_users) {
        if (u.account == account) {
          u.auth_user_id = get_field("authUserId");
          u.auth_user_name = get_field("authUserName");
          found = true;
          break;
        }
      }
      if (!found) {
        VisibleUser vu;
        vu.public_key = public_key;
        vu.account = account;
        vu.auth_user_id = get_field("authUserId");
        vu.auth_user_name = get_field("authUserName");
        domain->visible_users.push_back(vu);
      }
    }
    db.UpdateDomain(public_key, *domain);
    return;
  }

  if (entity_type == "export_audit") {
    std::string id = entity_id;
    if (id.empty()) {
      auto it = payload.find("id");
      if (it != payload.end()) {
        id = it->second;
      }
    }
    if (id.empty()) {
      return;
    }

    auto get_field = [&payload](const std::string& key) -> std::string {
      auto it = payload.find(key);
      return it != payload.end() ? it->second : "";
    };

    ExportAudit audit;
    try {
      audit.id = id.empty() ? 0 : std::stoll(id);
    } catch (...) {
      audit.id = 0;
    }
    audit.apply_code = get_field("applyCode");
    std::string apply_type_str = get_field("applyType");
    if (!apply_type_str.empty()) {
      try {
        audit.apply_type = std::stoi(apply_type_str);
      } catch (...) {
      }
    }
    audit.instance_code = get_field("instanceCode");
    audit.public_key = get_field("publicKey");
    if (audit.public_key.empty()) {
      audit.public_key = get_field("pubKey");
    }
    audit.applicant = get_field("applicant");
    audit.status = get_field("status");
    audit.apply_time = get_field("applyTime");
    audit.reason = get_field("reason");

    std::string file_count_str = get_field("fileCount");
    if (!file_count_str.empty()) {
      try {
        audit.file_count = std::stoi(file_count_str);
      } catch (...) {
      }
    }
    std::string total_size_str = get_field("totalFileSize");
    if (!total_size_str.empty()) {
      try {
        audit.total_file_size = std::stoll(total_size_str);
      } catch (...) {
      }
    }

    std::string file_paths_str = get_field("filePaths");
    if (!file_paths_str.empty()) {
      audit.file_items = json_helper::JsonArrayToFileItems(file_paths_str);
    }

    auto existing = db.GetExportAudit(id);
    if (existing) {
      db.UpdateExportAuditStatus(id, audit.status);
    } else {
      db.CreateExportAudit(audit);
    }
    return;
  }

  if (entity_type == "message") {
    std::string id = entity_id;
    if (id.empty()) {
      auto it = payload.find("id");
      if (it != payload.end()) {
        id = it->second;
      }
    }
    if (id.empty()) {
      return;
    }

    if (op == "delete") {
      db.DeleteMessage(id);
      return;
    }

    auto get_field = [&payload](const std::string& key) -> std::string {
      auto it = payload.find(key);
      return it != payload.end() ? it->second : "";
    };

    Message msg;
    try {
      msg.id = id.empty() ? 0 : std::stoll(id);
    } catch (...) {
      msg.id = 0;
    }
    msg.recipient = get_field("recipient");
    if (msg.recipient.empty()) {
      msg.recipient = db.LoadSession();
    }
    msg.message_code = get_field("messageCode");
    msg.content = get_field("content");
    msg.created_at = get_field("createdAt");
    if (msg.created_at.empty()) {
      msg.created_at = get_field("time");
    }
    msg.extra_info = get_field("extraInfo");
    if (msg.extra_info.empty()) {
      msg.extra_info = get_field("extInfo");
    }
    std::string read_str = get_field("read");
    msg.read = (read_str == "1" || read_str == "true");

    if (!msg.message_code.empty()) {
      db.AddMessage(msg);
      return;
    }

    auto existing = db.GetMessage(id);
    if (existing && !existing->read && msg.read) {
      db.MarkMessageAsRead(id);
    }
    return;
  }
}

void TriggerSync(const std::string& username) {
  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    return;
  }

  auto& sync_mgr = SyncManager::GetInstance();
  sync_mgr.SetAccount(username);
  sync_mgr.SetApplyChangeCallback(ApplyRemoteChange);

#if ENABLE_SYNC_API
  if (sync_mgr.StartSync()) {
    output::PrintInfo("数据同步完成");
  }
#endif
}

}  // namespace auth_commands
