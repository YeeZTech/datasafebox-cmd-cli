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

class UnarchiveCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "unarchive"; }
  const char* Summary() const override { return "恢复已归档安全域"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int UnarchiveCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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
  if (detail->is_archived == 0) {
    output::PrintInfo("安全域 \"" + ToStd(detail->domain_name) + "\" 未处于归档状态。");
    return 0;
  }

  const bridge::OpResult result = runtime.bridge.UnarchiveDomain(detail->domain_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("安全域 \"" + ToStd(detail->domain_name) + "\" 已恢复至默认列表。");
  return 0;
}

void UnarchiveCommand::PrintHelp() const {
  std::cout << "恢复已归档安全域 (dv domain unarchive)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain unarchive <安全域名称|安全域编号|公钥>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain unarchive \"研发数据域\"" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeUnarchiveCommand() {
  return std::make_unique<UnarchiveCommand>();
}

}  // namespace domain_commands
