#include <algorithm>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <sstream>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/auth/actions.h"
#include "cli/commands/auth/common.h"
#include "db/database.h"
#include "net/api_client.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace auth_commands {
namespace {

class LoginCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "login"; }
  const char* Summary() const override { return "用户登录"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int LoginCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)options;
  Database& db = Database::GetInstance();
  std::string current_user = db.LoadSession();
  if (!current_user.empty()) {
    std::string display_name = current_user;
    if (db.Open()) {
      display_name = db.ResolveUserDisplayName(current_user);
    }
    output::PrintInfo("已登录 " + display_name + " (" + current_user + ")，无需重复登录。");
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
  const std::string AuthUrl = sso_base_url +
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
    profile.auth_user_id = info_result.info.auth_user_id;
    profile.auth_user_name = info_result.info.auth_user_name;
    profile.phone = info_result.info.phone;
    profile.email = info_result.info.email;
    profile.avatar = info_result.info.avatar;
    profile.last_login_time = info_result.info.last_signin_time;
  } else {
    output::PrintError("获取用户信息失败: " + info_result.error);
    return 1;
  }

  if (profile.auth_user_id.empty()) {
    output::PrintError("Casdoor 返回 auth_user_id 为空，无法完成登录");
    return 1;
  }

  if (!db.OpenForAuthUserId(profile.auth_user_id)) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  profile.token = login_result.token;
  profile.refresh_token = login_result.refresh_token;
  if (!db.UpsertUserByAuthUserId(profile)) {
    output::PrintWarning("无法保存用户信息");
  }

  if (!db.SaveSession(profile.auth_user_id)) {
    output::PrintWarning("无法保存登录会话");
  }

  auto user = db.GetUserByAuthUserId(profile.auth_user_id);

  std::cout << std::endl;
  output::PrintSuccess("登录成功！");
  std::cout << "认证用户名: "
            << (user && !user->auth_user_name.empty()
                    ? user->auth_user_name
                    : db.ResolveUserDisplayName(profile.auth_user_id))
            << std::endl;
  std::cout << "认证用户ID: " << profile.auth_user_id << std::endl;
  std::cout << "登录时间: " << utils::GetCurrentTimestamp() << std::endl;

  return 0;
}

void LoginCommand::PrintHelp() const {
  std::cout << "用户登录 (dv auth login)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv auth login" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  执行后会输出三方登录链接，请在浏览器登录后将授权码输入命令行。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv auth login" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeLoginCommand() {
  return std::make_unique<LoginCommand>();
}

int Login(const CommandOptions& options) {
  return LoginCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace auth_commands
