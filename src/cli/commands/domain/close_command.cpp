#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "utils/table_printer.h"

namespace domain_commands {
namespace {

using cli_support::ToStd;

class CloseCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "close"; }
  const char* Summary() const override { return "关闭安全域"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int CloseCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto detail = cli_support::ResolveDomain(runtime, identifier, rc);
  if (!detail.has_value()) {
    return rc;
  }
  if (!EnsureCreator(runtime, *detail, "关闭安全域")) {
    return cli_support::kPermissionErrorCode;
  }
  if (!EnsureDomainWritable(*detail, "关闭安全域")) {
    return cli_support::kInvalidStateErrorCode;
  }

  if (!options.force && !output::Confirm("关闭后安全域进入只读状态，确认关闭安全域 \"" +
                                         ToStd(detail->domain_name) + "\" ?")) {
    output::PrintInfo("已取消。");
    return 0;
  }

  const bridge::OpResult result = runtime.bridge.CloseDomain(detail->domain_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("安全域 \"" + ToStd(detail->domain_name) + "\" 已关闭。");
  return 0;
}

void CloseCommand::PrintHelp() const {
  std::cout << "关闭安全域 (dv domain close)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain close <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --force  跳过确认提示" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain close \"研发数据域\"" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeCloseCommand() {
  return std::make_unique<CloseCommand>();
}

}  // namespace domain_commands
