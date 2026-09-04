#include <QDateTime>
#include <iostream>
#include <memory>

#include "bridge/jwt_claims.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/auth/actions.h"
#include "cli/commands/auth/common.h"
#include "config/cli_config.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace auth_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

class LoginCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "login"; }
  const char* Summary() const override { return "用户登录"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int LoginCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)options;
  const auto existing = bridge::session_store::Load();
  // 只有"仍然可用"的会话才短路。两类名存实亡的会话必须放行重新登录，否则用户
  // 只剩先 logout 再 login 一条路：
  // - owner 为空：缺少组织信息的旧会话，拦下会陷入"补不到 owner 又无法重登"的死锁。
  //   仅为历史遗留的 session.json 保留——owner 现在会随 LoginRequest 一起交给守护
  //   进程，不会再在登录后被回写抹掉（那会让这条兜底变成每次登录都触发）；
  // - token 已过期：业务命令此时一律提示"登录已过期，请使用 dv auth login 重新登录"，
  //   这里再答"无需重复登录"就是自相矛盾。
  const bool session_expired = existing.has_value() && bridge::IsJwtExpired(existing->access_token);
  if (existing.has_value() && !existing->owner.trimmed().isEmpty() && !session_expired) {
    const QString display =
        !existing->user_name.isEmpty() ? existing->user_name : existing->display_name;
    output::PrintInfo("已登录 " + ToStd(display) + " (" + ToStd(existing->user_id) +
                      ")，无需重复登录。");
    return 0;
  }
  if (session_expired) {
    const QString display =
        !existing->user_name.isEmpty() ? existing->user_name : existing->display_name;
    output::PrintInfo("上次登录 " + ToStd(display.isEmpty() ? existing->user_id : display) +
                      " 已过期，正在重新登录。");
  }

  const cli_config::ServerProfile& profile = cli_config::CurrentProfile();
  const std::string sso_base_url = TrimTrailingSlashes(profile.sso_url);
  const std::string client_id = profile.casdoor_client_id;
  const std::string redirect_uri = profile.casdoor_redirect_uri;
  const std::string state_url = profile.casdoor_state_url;
  if (sso_base_url.empty() || client_id.empty() || redirect_uri.empty() || state_url.empty()) {
    output::PrintError("Casdoor SSO 配置缺失，无法生成登录链接");
    return cli_support::kGeneralErrorCode;
  }

  const std::string auth_url = sso_base_url +
                               "/login/oauth/authorize?client_id=" + UrlEncode(client_id) +
                               "&response_type=code&redirect_uri=" + UrlEncode(redirect_uri) +
                               "&scope=read&state=" + UrlEncode(state_url);
  std::cout << std::endl;
  std::cout << "请在浏览器打开以下链接完成登录:" << std::endl;
  std::cout << auth_url << std::endl;

  const std::string auth_code = utils::ReadPassword("输入授权码: ");
  if (auth_code.empty()) {
    output::PrintError("授权码不能为空");
    return cli_support::kUnknownActionErrorCode;
  }

  if (!ctx.backend.Enabled()) {
    output::PrintError("后端接口未启用，无法完成授权登录");
    return cli_support::kGeneralErrorCode;
  }

  const auto login_result = ctx.backend.Login(ToQ(auth_code));
  if (!login_result.ok) {
    output::PrintError("调用 /api/user/login/callback 失败: " + ToStd(login_result.error));
    return cli_support::kGeneralErrorCode;
  }

  const auto info_result = ctx.casdoor.ResolveAccount(login_result.token);
  if (!info_result.ok) {
    output::PrintError("获取用户信息失败: " + ToStd(info_result.error));
    return cli_support::kGeneralErrorCode;
  }
  if (info_result.auth_user_id.isEmpty()) {
    output::PrintError("Casdoor 返回 auth_user_id 为空，无法完成登录");
    return cli_support::kGeneralErrorCode;
  }

  bridge::Session session;
  session.user_id = info_result.auth_user_id;
  session.user_name = info_result.auth_user_name;
  session.display_name = info_result.display_name;
  session.owner = info_result.owner;
  session.access_token = login_result.token;
  session.refresh_token = login_result.refresh_token;
  session.server_url = QLatin1String(profile.api_base_url);
  session.login_time = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

  QString save_error;
  if (!bridge::session_store::Save(session, &save_error)) {
    output::PrintError("无法保存登录会话: " + ToStd(save_error));
    return cli_support::kGeneralErrorCode;
  }

  // Hand the session to the daemon so a running dvagentd adopts it immediately;
  // if the daemon is down it will pick up the saved session.json on next start.
  QString daemon_error;
  if (!ctx.bridge.Login(session, &daemon_error)) {
    output::PrintWarning("守护进程未就绪，登录将在 dvagentd 启动后生效: " + ToStd(daemon_error));
  }

  const QString display = !session.user_name.isEmpty() ? session.user_name : session.display_name;
  std::cout << std::endl;
  output::PrintSuccess("登录成功！");
  std::cout << "认证用户名: " << ToStd(display.isEmpty() ? session.user_id : display) << std::endl;
  std::cout << "认证用户ID: " << ToStd(session.user_id) << std::endl;
  std::cout << "登录时间: " << ToStd(session.login_time) << std::endl;

  return 0;
}

void LoginCommand::PrintHelp() const {
  std::cout << "用户登录 (dv auth login)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv auth login" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  执行后会输出三方登录链接，请在浏览器登录后将授权码输入命令行。" << std::endl;
  std::cout << "  已登录且登录未过期时直接返回；登录已过期则无需先 logout，本命令" << std::endl;
  std::cout << "  会直接走一次重新登录。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv auth login" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeLoginCommand() {
  return std::make_unique<LoginCommand>();
}

}  // namespace auth_commands
