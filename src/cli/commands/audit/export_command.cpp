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

class AuditExportCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "export"; }
  const char* Summary() const override { return "审核导出申请"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AuditExportCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string apply_code = options.GetPositionalArg(0);
  const std::string file_code = options.GetOption("file-code");
  const std::string action = options.GetOption("action");
  const std::string reason = options.GetOption("reason", "");

  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (file_code.empty()) {
    output::PrintError("请提供文件编号 (--file-code)");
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
      FindAuditsByApplyCode(runtime, apply_code, bridge::kApplyTypeExport);
  if (matches.empty()) {
    output::PrintError("未找到文件导出申请: " + apply_code);
    return cli_support::kNotFoundErrorCode;
  }

  const AuditMatch* target = nullptr;
  for (const AuditMatch& match : matches) {
    if (match.audit.file_code == ToQ(file_code).trimmed()) {
      target = &match;
      break;
    }
  }
  if (!target) {
    output::PrintError("文件导出申请 \"" + apply_code + "\" 中未找到文件编号: " + file_code);
    return cli_support::kNotFoundErrorCode;
  }

  if (target->audit.status != 0) {
    output::PrintError("文件编号 \"" + file_code + "\" 状态为 \"" +
                       ToStd(bridge::AuditStatusText(target->audit.status)) + "\"，无法审核");
    return cli_support::kInvalidStateErrorCode;
  }
  if (!EnsureDomainAuditable(target->domain, "审核文件导出申请")) {
    return cli_support::kInvalidStateErrorCode;
  }

  const bridge::OpResult result = runtime.bridge.AuditRequest(
      target->audit.apply_code, target->audit.file_code, approved, ToQ(reason));
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  std::cout << std::endl;
  output::PrintSuccess("文件导出申请 \"" + apply_code + "\" 文件 \"" + file_code + "\" 已" +
                       (approved ? "授权" : "拒绝") + "。");
  return 0;
}

void AuditExportCommand::PrintHelp() const {
  std::cout << "审核导出申请 (dv audit export)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit export <申请编号> --file-code <文件编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --file-code <编号>  文件编号 (必填)" << std::endl;
  std::cout << "  --action <操作>     审核操作: approve/reject (必填)" << std::endl;
  std::cout << "  --reason <原因>     拒绝原因 (可选，仅 reject 时生效)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit export APPLY_xxx --file-code FILE_xxx --action approve" << std::endl;
  std::cout << "  dv audit export APPLY_xxx --file-code FILE_xxx --action reject --reason "
               "\"包含敏感数据\""
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeExportCommand() {
  return std::make_unique<AuditExportCommand>();
}

}  // namespace audit_commands
