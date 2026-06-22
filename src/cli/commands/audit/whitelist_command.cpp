#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "utils/table_printer.h"

namespace audit_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

class AuditWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "whitelist"; }
  const char* Summary() const override { return "审核应用白名单申请"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AuditWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string apply_code = options.GetPositionalArg(0);
  const std::string action = options.GetOption("action");
  const std::string reason = options.GetOption("reason", "");

  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return cli_support::kUnknownActionErrorCode;
  }
  bool approved = false;
  if (!ParseAuditAction(action, &approved)) {
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const std::vector<AuditMatch> matches =
      FindAuditsByApplyCode(runtime, apply_code, bridge::kApplyTypeWhitelist);
  if (matches.empty()) {
    output::PrintError("未找到应用白名单申请: " + apply_code);
    return cli_support::kNotFoundErrorCode;
  }
  const AuditMatch& match = matches.front();

  if (match.audit.status != 0) {
    output::PrintError("应用白名单申请 \"" + apply_code + "\" 状态为 \"" +
                       ToStd(bridge::AuditStatusText(match.audit.status)) + "\"，无法审核");
    return cli_support::kInvalidStateErrorCode;
  }
  if (!EnsureDomainAuditable(match.domain, "审核应用白名单申请")) {
    return cli_support::kInvalidStateErrorCode;
  }

  // 白名单申请按整单审批：SDK 按申请编号批量处理全部文件。
  const bridge::OpResult result =
      runtime.bridge.AuditRequest(ToQ(apply_code), match.audit.file_code, approved, ToQ(reason));
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  std::cout << std::endl;
  output::PrintSuccess("应用白名单申请 \"" + apply_code + "\" 已" + (approved ? "授权" : "拒绝") +
                       "。");
  return 0;
}

void AuditWhitelistCommand::PrintHelp() const {
  std::cout << "审核应用白名单申请 (dv audit whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit whitelist <申请编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve/reject (必填)" << std::endl;
  std::cout << "  --reason <原因>  拒绝原因 (可选，仅 reject 时生效)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit whitelist APPLY_xxx --action approve" << std::endl;
  std::cout << "  dv audit whitelist APPLY_xxx --action reject --reason \"不符合规范\""
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeWhitelistCommand() {
  return std::make_unique<AuditWhitelistCommand>();
}

}  // namespace audit_commands
