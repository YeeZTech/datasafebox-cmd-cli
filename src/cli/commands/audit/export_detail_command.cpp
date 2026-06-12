#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

#include <core/byte.h>

#include "cli/audit_commands.h"
#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "services/domain_key_service.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using services::AggregateWhitelistApplyState;
using services::AggregateWhitelistApplyStatus;
using services::ChooseApplicant;
using services::ChooseCreator;
using services::DisplayNullableText;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::IsNullLiteral;

namespace audit_commands {
namespace {

class ExportDetailCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "export-detail"; }
  const char* Summary() const override { return "查看导出申请详情"; }
  int Run(const cli_support::AppContext& app_ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ExportDetailCommand::Run(const cli_support::AppContext& app_ctx,
                             const CommandOptions& options) {
  std::string apply_code = options.GetPositionalArg(0);
  std::string file_code = options.GetOption("file-code");

  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return 2;
  }
  if (file_code.empty()) {
    output::PrintError("请提供文件编号 (--file-code)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  ApplyAuditContext ctx;
  int rc = LoadApplyAuditContext(db, apply_code, 2, "查看", ctx);
  if (rc != 0) {
    return rc;
  }

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    std::string hydrate_error;
    if (!HydrateApplyAuditFilesFromBackendIfNeeded(db, api, token, *ctx.request, *ctx.instance,
                                                   file_code, false, hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
  }

  export_audit_utils::EnsurePendingFileStatuses(ctx.request->file_items);
  const FileItem* target_item = FindFileItemByCode(ctx.request->file_items, file_code);
  if (!target_item) {
    output::PrintError("文件导出申请 \"" + ctx.request->apply_code +
                       "\" 中未找到文件编号: " + file_code);
    return 5;
  }

  std::cout << std::endl;
  std::cout << "文件导出申请详情" << std::endl;

  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", ctx.request->apply_code},
      {"文件编号", target_item->file_code.empty() ? "-" : target_item->file_code},
      {"状态", export_audit_utils::NormalizeFileStatus(target_item->status)},
      {"申请方", ResolveDisplayName(db, ctx.request->applicant.empty() ? ctx.instance->creator
                                                                       : ctx.request->applicant)},
      {"申请时间", ctx.request->apply_time},
      {"文件名称", DisplayFileName(*target_item)},
      {"文件大小", output::FormatFileSize(target_item->file_size)},
      {"导出原因", DisplayNullableText(ctx.request->reason)}};
  output::PrintDetailBox("申请详情", items);

  return 0;
}

void ExportDetailCommand::PrintHelp() const {
  std::cout << "查看导出申请详情 (dv audit export-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit export-detail <申请编号> --file-code <文件编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --file-code <文件编号>  指定要查看的文件编号 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit export-detail A17735869339174558 --file-code F17735869339170001"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeExportDetailCommand() {
  return std::make_unique<ExportDetailCommand>();
}

int ExportDetail(const CommandOptions& options) {
  return ExportDetailCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace audit_commands
