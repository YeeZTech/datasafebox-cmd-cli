#include <iostream>
#include <memory>
#include <string>

#include "cli/command.h"
#include "cli/command_support.h"
#include "config/cli_config.h"
#include "utils/table_printer.h"

namespace config_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

class UseCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "use"; }
  const char* Summary() const override { return "设置默认环境 (test/prod)"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int UseCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  (void)ctx;
  const std::string env = options.GetPositionalArg(0);
  if (env.empty()) {
    output::PrintError("请指定环境: dv config use <test|prod>");
    return cli_support::kUnknownActionErrorCode;
  }

  QString error;
  if (!cli_config::SetPersistedEnvId(ToQ(env), &error)) {
    output::PrintError(ToStd(error));
    return cli_support::kUnknownActionErrorCode;
  }

  output::PrintSuccess("默认环境已切换为 " + ToStd(cli_config::CurrentEnvId()));
  // 切换后当前环境若尚未登录，提示用户登录（数据按环境隔离，互不影响）。
  // 会话已过期与尚未登录一样都需要重新登录，否则用户会带着一个用不了的会话
  // 进入新环境，直到第一条业务命令才发现。
  switch (cli_support::CurrentLoginState()) {
    case cli_support::LoginState::kLoggedOut:
      output::PrintInfo("该环境尚未登录，请运行: dv auth login");
      break;
    case cli_support::LoginState::kExpired:
      output::PrintInfo("该环境的登录已过期，请运行: dv auth login");
      break;
    case cli_support::LoginState::kActive:
      break;
  }
  return 0;
}

void UseCommand::PrintHelp() const {
  std::cout << "设置默认环境 (dv config use)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv config use <test|prod>" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  写入持久化默认环境（所有后续命令生效，直到再次切换）。" << std::endl;
  std::cout << "  仅想临时改一条命令的环境时，用 --env / DV_ENV，不必改默认。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv config use test" << std::endl;
  std::cout << "  dv config use prod" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeUseCommand() { return std::make_unique<UseCommand>(); }

}  // namespace config_commands
