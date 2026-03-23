#include "auth_commands.h"
#include <algorithm>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <sstream>

#include "db/database.h"
#include "net/api_client.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace {
std::string TrimTrailingSlashes(std::string value) {
  while (!value.empty() && value.back() == '/') {
    value.pop_back();
  }
  return value;
}

std::string UrlEncode(const std::string& value) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::uppercase << std::hex;

  for (unsigned char ch : value) {
    if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
      out << static_cast<char>(ch);
      continue;
    }
    out << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(ch);
  }

  return out.str();
}
}  // namespace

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

  std::string sso_base_url = TrimTrailingSlashes(DIANSHU_SSO_SERVICE_URL);
  const std::string client_id = CASDOOR_CLIENT_ID;
  const std::string redirect_uri = CASDOOR_REDIRECT_URI;
  const std::string state_url = CASDOOR_STATE_URL;
  if (sso_base_url.empty() || client_id.empty() || redirect_uri.empty() || state_url.empty()) {
    output::PrintError("Casdoor SSO 配置缺失，无法生成登录链接");
    return 1;
  }

  const std::string encoded_client_id = UrlEncode(client_id);
  const std::string encoded_redirect_uri = UrlEncode(redirect_uri);
  const std::string encoded_state_url = UrlEncode(state_url);
  const std::string AuthUrl =
      sso_base_url +
      "/login/oauth/authorize?client_id=" + encoded_client_id +
      "&response_type=code&redirect_uri=" + encoded_redirect_uri +
      "&scope=read&state=" + encoded_state_url;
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
    profile.username = info_result.info.display_name;
    if (profile.username.empty()) {
      profile.username = info_result.info.name;
    }
    profile.auth_user_id = info_result.info.id;
    profile.auth_user_name = info_result.info.name;
    profile.phone = info_result.info.phone;
    profile.email = info_result.info.email;
    profile.avatar = info_result.info.avatar;
    profile.last_login_time = info_result.info.last_signin_time;
    profile.is_set_password = false;
  } else {
    output::PrintError("获取用户信息失败: " + info_result.error);
    return 1;
  }

  std::string username = profile.username;
  if (username.empty()) {
    output::PrintError("Casdoor 返回 displayName/name 为空，无法完成登录");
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

  if (!db.UpdateUserTokens(username, login_result.token, login_result.refresh_token)) {
    output::PrintWarning("无法保存token信息");
  }

  if (profile.auth_user_id.empty() || profile.auth_user_name.empty()) {
    std::string search_name =
        profile.auth_user_name.empty() ? profile.username : profile.auth_user_name;
    if (!search_name.empty()) {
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
    }
  }

  if (!db.UpdateUserInfo(username, profile)) {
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
    db.UpdateUserTokens(user->username, "", "");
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

}  // namespace auth_commands
