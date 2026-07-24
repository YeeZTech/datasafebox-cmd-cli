#include <iostream>
#include <memory>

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

  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", ToStd(first.audit.apply_code)},
      {"所属安全域", ToStd(first.domain.domain_name)},
      {"申请方", ResolveDisplayName(runtime, first.audit.applicant_user_id)},
      {"安全域实例名称",
       ResolveInstanceName(runtime, first.domain.domain_code, first.audit.instance_code)},
      {"状态", ToStd(bridge::AuditStatusText(first.audit.status))},
      {"有效期至", instance_commands::FormatExpireAt(first.audit.expire_at)},
      {"申请时间", ToStd(bridge::FormatTimestamp(first.audit.created_at))}};
  std::cout << std::endl;
  output::PrintDetailBox("申请详情", items);

  output::PrintSectionHeader("申请文件");
  TablePrinter table;
  table.SetHeaders({"#", "文件编号", "文件名称", "文件哈希"});
  int index = 1;
  for (const AuditMatch& match : matches) {
    table.AddRow({std::to_string(index++),
                  match.audit.file_code.isEmpty() ? "-" : ToStd(match.audit.file_code),
                  match.audit.file_name.isEmpty() ? "-" : ToStd(match.audit.file_name),
                  match.audit.file_hash.isEmpty() ? "-" : ToStd(match.audit.file_hash)});
  }
  table.Print();

  return 0;
}

void WhitelistDetailCommand::PrintHelp() const {
  std::cout << "查看应用白名单申请详情 (dv audit whitelist-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit whitelist-detail <申请编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit whitelist-detail APPLY_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeWhitelistDetailCommand() {
  return std::make_unique<WhitelistDetailCommand>();
}

}  // namespace audit_commands
