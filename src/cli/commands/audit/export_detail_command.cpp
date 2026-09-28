#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace audit_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToQ;
using cli_support::ToStd;

class ExportDetailCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "export-detail"; }
  const char* Summary() const override { return "查看导出申请详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ExportDetailCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string apply_code = options.GetPositionalArg(0);
  const std::string file_code = options.GetOption("file-code", "");
  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  std::vector<AuditMatch> matches =
      FindAuditsByApplyCode(runtime, apply_code, bridge::kApplyTypeExport);
  if (matches.empty()) {
    output::PrintError("未找到文件导出申请: " + apply_code);
    return cli_support::kNotFoundErrorCode;
  }

  if (!file_code.empty()) {
    std::vector<AuditMatch> filtered;
    for (const AuditMatch& match : matches) {
      if (match.audit.file_code == ToQ(file_code).trimmed()) {
        filtered.push_back(match);
      }
    }
    if (filtered.empty()) {
      output::PrintError("文件导出申请 \"" + apply_code + "\" 中未找到文件编号: " + file_code);
      return cli_support::kNotFoundErrorCode;
    }
    matches = filtered;
  }

  const AuditMatch& first = matches.front();
  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", ToStd(first.audit.apply_code)},
      {"所属安全域", ToStd(first.domain.domain_name)},
      {"申请方", ResolveDisplayName(runtime, first.audit.applicant_user_id)},
      {"安全域实例名称",
       ResolveInstanceName(runtime, first.domain.domain_code, first.audit.instance_code)},
      {"申请时间", ToStd(bridge::FormatTimestamp(first.audit.created_at))}};
  std::cout << std::endl;
  output::PrintDetailBox("申请详情", items);

  output::PrintSectionHeader("申请文件");
  TablePrinter table;
  table.SetHeaders({"#", "文件编号", "文件名称", "文件大小", "状态", "导出位置"});
  int index = 1;
  for (const AuditMatch& match : matches) {
    table.AddRow({std::to_string(index++),
                  match.audit.file_code.isEmpty() ? "-" : ToStd(match.audit.file_code),
                  match.audit.file_name.isEmpty() ? "-" : ToStd(match.audit.file_name),
                  output::FormatFileSize(static_cast<long long>(match.audit.file_size)),
                  ToStd(bridge::AuditStatusText(match.audit.status)),
                  ToStd(bridge::ExportResultText(match.audit))});
  }
  table.Print();

  return 0;
}

void ExportDetailCommand::PrintHelp() const {
  std::cout << "查看导出申请详情 (dv audit export-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit export-detail <申请编号> [--file-code <文件编号>]" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit export-detail APPLY_xxx" << std::endl;
  std::cout << "  dv audit export-detail APPLY_xxx --file-code FILE_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeExportDetailCommand() {
  return std::make_unique<ExportDetailCommand>();
}

}  // namespace audit_commands
