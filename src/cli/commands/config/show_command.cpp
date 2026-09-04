#include <iostream>
#include <memory>
#include <string>

#include "bridge/jwt_claims.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "config/cli_config.h"
#include "utils/table_printer.h"

namespace config_commands {
namespace {

using cli_support::ToStd;

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "查看当前环境与端点"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)ctx;
  (void)options;

  const QString env = cli_config::CurrentEnvId();
  const cli_config::ServerProfile& profile = cli_config::CurrentProfile();
  const QString persisted = cli_config::PersistedEnvId();
  const std::string default_text = persisted.isEmpty() ? "(未设置，回退 prod)" : ToStd(persisted);
  const cli_support::LoginState login_state = cli_support::CurrentLoginState();
  const bool logged_in = login_state != cli_support::LoginState::kLoggedOut;
  const bool expired = login_state == cli_support::LoginState::kExpired;

  if (options.format == "json") {
    std::cout << "{\n";
    std::cout << "  \"env\": \"" << ToStd(env) << "\",\n";
    std::cout << "  \"default\": \"" << (persisted.isEmpty() ? "" : ToStd(persisted)) << "\",\n";
    std::cout << "  \"api_base_url\": \"" << profile.api_base_url << "\",\n";
    std::cout << "  \"sso_url\": \"" << profile.sso_url << "\",\n";
    std::cout << "  \"openbao_url\": \"" << profile.openbao_url << "\",\n";
    // logged_in 保持"有没有会话"的原义，过期与否另开一个字段：既让脚本能区分，
    // 又不改变已有脚本对 logged_in 的判断。
    std::cout << "  \"logged_in\": " << (logged_in ? "true" : "false") << ",\n";
    std::cout << "  \"expired\": " << (expired ? "true" : "false") << "\n";
    std::cout << "}" << std::endl;
    return 0;
  }

  std::cout << "当前环境:      " << ToStd(env) << std::endl;
  std::cout << "默认(持久化):  " << default_text << std::endl;
  std::cout << "API 服务:      " << profile.api_base_url << std::endl;
  std::cout << "SSO 服务:      " << profile.sso_url << std::endl;
  std::cout << "OpenBao 服务:  " << profile.openbao_url << std::endl;
  std::cout << "登录状态:      "
            << (!logged_in ? "未登录" : (expired ? "已登录(已过期)" : "已登录")) << std::endl;
  if (logged_in) {
    std::cout << "当前用户:      " << cli_support::GetCurrentUser() << std::endl;
  }
  if (expired) {
    output::PrintWarning(bridge::kSessionExpiredMessage);
  }
  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "查看当前环境与端点 (dv config show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv config show [--format table|json]" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv config show" << std::endl;
  std::cout << "  dv config show --format json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

}  // namespace config_commands
