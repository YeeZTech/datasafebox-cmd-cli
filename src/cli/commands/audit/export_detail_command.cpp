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
  QString apply_reason = first.audit.apply_reason.trimmed();
  QString reject_reason = first.audit.reject_reason.trimmed();
  bool has_any_reject_reason = !reject_reason.isEmpty();
  for (const AuditMatch& match : matches) {
    if (apply_reason.isEmpty() && !match.audit.apply_reason.trimmed().isEmpty()) {
      apply_reason = match.audit.apply_reason.trimmed();
    }
    if (!match.audit.reject_reason.trimmed().isEmpty()) {
      if (reject_reason.isEmpty()) {
        reject_reason = match.audit.reject_reason.trimmed();
      }
      has_any_reject_reason = true;
    }
  }

  const std::string applicant = ResolveDisplayName(runtime, first.audit.applicant_user_id);
  const std::string instance_name =
      ResolveInstanceName(runtime, first.domain.domain_code, first.audit.instance_code);

  if (options.format == "json") {
    TablePrinter json_table;
    json_table.SetHeaders({"申请编号", "所属安全域", "申请方", "安全域实例编号", "安全域实例名称",
                           "状态", "状态码", "申请时间", "申请原因", "拒绝原因", "文件编号",
                           "文件名称", "文件哈希", "文件大小"});
    for (const AuditMatch& match : matches) {
      const QString row_apply_reason = match.audit.apply_reason.trimmed().isEmpty()
                                           ? apply_reason
                                           : match.audit.apply_reason.trimmed();
      const QString row_reject_reason = match.audit.reject_reason.trimmed();
      json_table.AddRow(
          {ToStd(match.audit.apply_code), ToStd(match.domain.domain_name), applicant,
           ToStd(match.audit.instance_code), instance_name,
           ToStd(bridge::AuditStatusText(match.audit.status)), std::to_string(match.audit.status),
           ToStd(bridge::FormatTimestamp(match.audit.created_at)), ToStd(row_apply_reason),
           ToStd(row_reject_reason), ToStd(match.audit.file_code), ToStd(match.audit.file_name),
           ToStd(match.audit.file_hash), std::to_string(match.audit.file_size)});
    }
    json_table.PrintJson();
    return 0;
  }

  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", ToStd(first.audit.apply_code)},
      {"所属安全域", ToStd(first.domain.domain_name)},
      {"申请方", applicant},
      {"安全域实例名称", instance_name},
      {"申请时间", ToStd(bridge::FormatTimestamp(first.audit.created_at))},
      {"申请原因", apply_reason.isEmpty() ? "-" : ToStd(apply_reason)}};
  if (!reject_reason.isEmpty()) {
    items.emplace_back("拒绝原因", ToStd(reject_reason));
  }
  std::cout << std::endl;
  output::PrintDetailBox("申请详情", items);

  output::PrintSectionHeader("申请文件");
  TablePrinter table;
  if (has_any_reject_reason) {
    table.SetHeaders({"#", "文件编号", "文件名称", "文件哈希", "文件大小", "状态", "拒绝原因"});
  } else {
    table.SetHeaders({"#", "文件编号", "文件名称", "文件哈希", "文件大小", "状态"});
  }
  int index = 1;
  for (const AuditMatch& match : matches) {
    std::vector<std::string> row = {
        std::to_string(index++),
        match.audit.file_code.isEmpty() ? "-" : ToStd(match.audit.file_code),
        match.audit.file_name.isEmpty() ? "-" : ToStd(match.audit.file_name),
        match.audit.file_hash.isEmpty() ? "-" : ToStd(match.audit.file_hash),
        output::FormatFileSize(static_cast<long long>(match.audit.file_size)),
        ToStd(bridge::AuditStatusText(match.audit.status))};
    if (has_any_reject_reason) {
      const QString row_reject = match.audit.reject_reason.trimmed();
      row.push_back(row_reject.isEmpty() ? "-" : ToStd(row_reject));
    }
    table.AddRow(row);
  }
  table.Print();

  return 0;
}

void ExportDetailCommand::PrintHelp() const {
  std::cout << "查看导出申请详情 (dv audit export-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit export-detail <申请编号> [--file-code <文件编号>] [--format <格式>]"
            << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --file-code <文件编号>  仅查看该申请中的指定文件" << std::endl;
  std::cout << "  --format <格式>         输出格式: table (默认), json" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit export-detail APPLY_xxx" << std::endl;
  std::cout << "  dv audit export-detail APPLY_xxx --file-code FILE_xxx" << std::endl;
  std::cout << "  dv audit export-detail APPLY_xxx --format json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeExportDetailCommand() {
  return std::make_unique<ExportDetailCommand>();
}

}  // namespace audit_commands
