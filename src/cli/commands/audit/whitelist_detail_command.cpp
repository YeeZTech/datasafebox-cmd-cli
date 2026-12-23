#include <iostream>
#include <memory>

#include "bridge/argv_whitelist_input.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace audit_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToStd;

class WhitelistDetailCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "whitelist-detail"; }
  const char* Summary() const override { return "查看应用白名单申请详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int WhitelistDetailCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string apply_code = options.GetPositionalArg(0);
  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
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
  const AuditMatch& first = matches.front();

  // 命令行那一行是整单的主体：审核人签的就是它的哈希。先找出来，表格和 JSON
  // 都要用。
  QString apply_cmdline;
  int apply_match_mode = 0;
  bool has_cmdline = false;
  for (const AuditMatch& match : matches) {
    if (bridge::ParseArgvDisplay(match.audit.file_name, &apply_cmdline, &apply_match_mode)) {
      has_cmdline = true;
      break;
    }
  }

  QString apply_reason = first.audit.apply_reason.trimmed();
  QString reject_reason = first.audit.reject_reason.trimmed();
  for (const AuditMatch& match : matches) {
    if (apply_reason.isEmpty() && !match.audit.apply_reason.trimmed().isEmpty()) {
      apply_reason = match.audit.apply_reason.trimmed();
    }
    if (reject_reason.isEmpty() && !match.audit.reject_reason.trimmed().isEmpty()) {
      reject_reason = match.audit.reject_reason.trimmed();
    }
  }

  if (options.format == "json") {
    TablePrinter json_table;
    json_table.SetHeaders({"申请编号", "所属安全域", "申请方", "安全域实例编号", "状态", "状态码",
                           "有效期至", "申请时间", "申请原因", "拒绝原因", "命令行", "匹配模式",
                           "文件编号", "文件名称", "文件哈希", "文件大小", "是否主程序"});
    for (const AuditMatch& match : matches) {
      QString row_cmdline;
      int row_match_mode = 0;
      const bool row_is_cmdline =
          bridge::ParseArgvDisplay(match.audit.file_name, &row_cmdline, &row_match_mode);
      const QString row_apply_reason = match.audit.apply_reason.trimmed().isEmpty()
                                           ? apply_reason
                                           : match.audit.apply_reason.trimmed();
      const QString row_reject_reason = match.audit.reject_reason.trimmed().isEmpty()
                                            ? reject_reason
                                            : match.audit.reject_reason.trimmed();
      json_table.AddRow(
          {ToStd(first.audit.apply_code), ToStd(first.domain.domain_name),
           ResolveDisplayName(runtime, first.audit.applicant_user_id),
           ToStd(first.audit.instance_code), ToStd(bridge::AuditStatusText(first.audit.status)),
           std::to_string(first.audit.status),
           instance_commands::FormatExpireAt(first.audit.expire_at),
           ToStd(bridge::FormatTimestamp(first.audit.created_at)), ToStd(row_apply_reason),
           ToStd(row_reject_reason), has_cmdline ? ToStd(apply_cmdline) : "",
           has_cmdline ? ToStd(bridge::MatchModeText(apply_match_mode)) : "",
           ToStd(match.audit.file_code),
           row_is_cmdline ? ToStd(row_cmdline) : ToStd(match.audit.file_name),
           ToStd(match.audit.file_hash), std::to_string(match.audit.file_size),
           match.audit.is_master ? "true" : "false"});
    }
    json_table.PrintJson();
    return 0;
  }

  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", ToStd(first.audit.apply_code)},
      {"所属安全域", ToStd(first.domain.domain_name)},
      {"申请方", ResolveDisplayName(runtime, first.audit.applicant_user_id)},
      {"安全域实例名称",
       ResolveInstanceName(runtime, first.domain.domain_code, first.audit.instance_code)},
      {"状态", ToStd(bridge::AuditStatusText(first.audit.status))},
      {"有效期至", instance_commands::FormatExpireAt(first.audit.expire_at)},
      {"申请时间", ToStd(bridge::FormatTimestamp(first.audit.created_at))},
      {"申请原因", apply_reason.isEmpty() ? "-" : ToStd(apply_reason)}};
  if (!reject_reason.isEmpty()) {
    items.emplace_back("拒绝原因", ToStd(reject_reason));
  }
  std::cout << std::endl;
  output::PrintDetailBox("申请详情", items);

  // 细粒度申请里有一条"文件"其实是命令行本身：后端只存 fileName/fileHash，
  // 审核人签的就是这一行的哈希，于是命令行也被服务端背书。把它单独提到前面，
  // 否则它会混在依赖库里，审核人根本注意不到自己批的是什么。
  for (const AuditMatch& match : matches) {
    QString cmdline;
    int match_mode = 0;
    if (!bridge::ParseArgvDisplay(match.audit.file_name, &cmdline, &match_mode)) {
      continue;
    }
    // 命令文本本身就是最清楚的标题；不要再在标题和字段名中重复“命令行”。
    output::PrintDetailBox(
        ToStd(cmdline),
        {{"匹配模式", ToStd(bridge::MatchModeText(match_mode))},
         {"哈希", match.audit.file_hash.isEmpty() ? "-" : ToStd(match.audit.file_hash)}});
    output::PrintInfo(
        "该进程只有以这条命令行启动时才获得豁免；被按内容锁定的参数文件改动后同样失效。");
    break;
  }
  if (!has_cmdline) {
    output::PrintInfo("这是一条按可执行文件授权的白名单：该程序以任何命令行启动都获得豁免。");
  }

  output::PrintSectionHeader("申请文件");
  TablePrinter table;
  table.SetHeaders({"#", "文件编号", "文件名称", "文件哈希"});
  int index = 1;
  for (const AuditMatch& match : matches) {
    QString cmdline;
    const bool is_cmdline = bridge::ParseArgvDisplay(match.audit.file_name, &cmdline, nullptr);
    table.AddRow({std::to_string(index++),
                  match.audit.file_code.isEmpty() ? "-" : ToStd(match.audit.file_code),
                  is_cmdline
                      ? ToStd(cmdline)
                      : (match.audit.file_name.isEmpty() ? "-" : ToStd(match.audit.file_name)),
                  match.audit.file_hash.isEmpty() ? "-" : ToStd(match.audit.file_hash)});
  }
  table.Print();

  return 0;
}

void WhitelistDetailCommand::PrintHelp() const {
  std::cout << "查看应用白名单申请详情 (dv audit whitelist-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit whitelist-detail <申请编号> [--format <格式>]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --format <格式>  输出格式: table (默认), json" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit whitelist-detail APPLY_xxx" << std::endl;
  std::cout << "  dv audit whitelist-detail APPLY_xxx --format json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeWhitelistDetailCommand() {
  return std::make_unique<WhitelistDetailCommand>();
}

}  // namespace audit_commands
