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

class AuditExportCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "export"; }
  const char* Summary() const override { return "审核导出申请"; }
  int Run(const cli_support::AppContext& app_ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AuditExportCommand::Run(const cli_support::AppContext& app_ctx, const CommandOptions& options) {
  std::string apply_code = options.GetPositionalArg(0);
  std::string file_code = options.GetOption("file-code");
  std::string action = options.GetOption("action");

  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return 2;
  }
  if (file_code.empty()) {
    output::PrintError("请提供文件编号 (--file-code)");
    return 2;
  }
  if (action.empty()) {
    output::PrintError("请提供审核操作 (--action): approve 或 reject");
    return 2;
  }
  if (action != "approve" && action != "reject") {
    output::PrintError("审核操作必须是 'approve' 或 'reject'");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  ApplyAuditContext ctx;
  int rc = LoadApplyAuditContext(db, apply_code, 2, "审核", ctx);
  if (rc != 0) {
    return rc;
  }
  if (!EnsureDomainNotClosedForAudit(*ctx.domain_detail, "审核文件导出申请")) {
    return 7;
  }
  if (ctx.request->status != "待审核") {
    output::PrintError("文件导出申请 \"" + ctx.request->apply_code + "\" 状态为 \"" +
                       ctx.request->status + "\"，无法审核");
    return 7;
  }

  export_audit_utils::EnsurePendingFileStatuses(ctx.request->file_items);
  FileItem* target_item = FindFileItemByCode(ctx.request->file_items, file_code);
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    std::string hydrate_error;
    if (!HydrateApplyAuditFilesFromBackendIfNeeded(db, api, token, *ctx.request, *ctx.instance,
                                                   file_code, action == "approve", hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
    target_item = FindFileItemByCode(ctx.request->file_items, file_code);
  }
  if (!target_item) {
    output::PrintError("文件导出申请 \"" + ctx.request->apply_code +
                       "\" 中未找到文件编号: " + file_code);
    return 5;
  }

  std::string current_file_status = export_audit_utils::NormalizeFileStatus(target_item->status);
  if (!export_audit_utils::IsPendingFileStatus(current_file_status)) {
    output::PrintError("文件编号 \"" + file_code + "\" 状态为 \"" + current_file_status +
                       "\"，无法审核");
    return 7;
  }
  if (target_item->file_hash.empty() && action == "approve") {
    output::PrintError("文件编号 \"" + file_code + "\" 缺少 file_hash，无法生成 approveSign");
    return 7;
  }

  auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
  std::string token = current_user_info ? current_user_info->token : "";
  std::string approve_sign;
  if (action == "approve") {
    std::string domain_private_key_hex;
    std::string decrypt_error;
    if (!services::DomainKeyService(db, api).ResolveStoredDomainPrivateKeyHex(
            token, *ctx.domain_detail, domain_private_key_hex, decrypt_error)) {
      output::PrintError("解密安全域私钥失败: " + decrypt_error);
      return 1;
    }

    std::string sign_error;
    if (!encrypt_utils::BuildApproveSign(domain_private_key_hex, target_item->file_hash,
                                         approve_sign, sign_error)) {
      output::PrintError("生成 approveSign 失败(fileCode=" + target_item->file_code +
                         "): " + sign_error);
      return 1;
    }
  }

  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instanceApply/approve");
      return 1;
    }

    int is_approved = (action == "approve") ? 1 : 2;
    if (!api.ApproveInstanceApply(token, ctx.request->apply_code, target_item->file_code,
                                  is_approved, approve_sign, "", &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 审核文件导出申请(fileCode=" + target_item->file_code +
                         ")");
      return 1;
    }
  }

  target_item->status = (action == "approve") ? "已授权" : "已拒绝";
  if (action == "approve") {
    target_item->approve_sig = approve_sign;
  } else {
    target_item->approve_sig.clear();
  }
  ctx.request->status = export_audit_utils::AggregateApplyStatus(ctx.request->file_items);

  if (!db.CreateAudit(*ctx.request)) {
    output::PrintError("审核操作失败");
    return 1;
  }

  std::cout << std::endl;
  if (action == "approve") {
    output::PrintSuccess("文件导出申请已通过！");
    std::cout << std::endl;
    std::cout << "申请编号 \"" << ctx.request->apply_code << "\" 文件编号 \"" << file_code
              << "\" 状态已更新为: 已授权" << std::endl;
  } else {
    output::PrintSuccess("文件导出申请已拒绝。");
    std::cout << std::endl;
    std::cout << "申请编号 \"" << ctx.request->apply_code << "\" 文件编号 \"" << file_code
              << "\" 状态已更新为: 已拒绝" << std::endl;
  }
  std::cout << "申请编号 \"" << ctx.request->apply_code
            << "\" 当前整体状态: " << ctx.request->status << std::endl;
  if (action == "approve" && ctx.request->status == "已授权") {
    std::cout << "申请者 \"" << ResolveDisplayName(db, ctx.instance->creator)
              << "\" 现在可以导出相关文件。" << std::endl;
  }

  return 0;
}

void AuditExportCommand::PrintHelp() const {
  std::cout << "审核导出申请 (dv audit export)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit export <申请编号> --file-code <文件编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --file-code <文件编号>  指定要审核的文件编号 (必填)" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout
      << "  dv audit export A17735869339174558 --file-code F17735869339170001 --action approve"
      << std::endl;
  std::cout << "  dv audit export A17735869339174558 --file-code F17735869339170001 --action reject"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeAuditExportCommand() {
  return std::make_unique<AuditExportCommand>();
}

int AuditExport(const CommandOptions& options) {
  return AuditExportCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace audit_commands
