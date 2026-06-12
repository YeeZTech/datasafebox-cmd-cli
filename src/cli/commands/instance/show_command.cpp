#include <chrono>
#include <cstdlib>
#include <iostream>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <vector>

#include <core/byte.h>
#include <crypto/stdeth.h>
#include <toolkit/terminus.h>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/instance_commands.h"
#include "cli/instance_whitelist_utils.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "kernel/trammel_client.h"
#include "net/api_client.h"
#include "net/sentry_client.h"
#include "services/audit_file_items.h"
#include "services/auto_submit_service.h"
#include "services/backend_labels.h"
#include "services/domain_key_service.h"
#include "services/instance_extra.h"
#include "services/instance_sync.h"
#include "storage/disk_provisioner.h"
#include "storage/luks_volume.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::AggregateWhitelistApplyState;
using services::AggregateWhitelistApplyStatus;
using services::AutoSubmitSummary;
using services::BuildAclJson;
using services::ChooseApplicant;
using services::DomainKeyService;
using services::GetWhitelistAuditMainItem;
using services::InstanceStatusFromBackend;
using services::IsNullLiteral;
using services::ParseAclFiles;
using services::ParseTrammelDomainId;
using services::RefreshApplyAuditFromBackend;
using services::RefreshLocalInstanceForList;
using services::ResolveDeleteEffectiveStatus;
using services::SyncInstanceApplyAuditsForShow;
using services::WithForwardedSkey;
using services::WithTrammelDomainId;
using storage::InstanceMountState;

namespace instance_commands {
namespace {

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "查看实例详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string section = options.GetOption("section", "all");
  AutoSubmitSummary auto_submit_summary;

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  auto& api = api_client::Client::Instance();
  std::string token;

  {
    if (!api.Enabled()) {
      output::PrintError("后端接口未启用，无法调用 /api/instance/detail");
      return 1;
    }

    auto current_user_info = db.GetUserByAuthUserId(auth_commands::GetCurrentUser());
    token = current_user_info ? current_user_info->token : "";
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instance/detail");
      return 1;
    }

    std::string instance_code = instance->instance_code;
    auto detail_result = api.DetailDomainInstance(token, instance_code);
    if (!detail_result.ok) {
      output::PrintError("调用后端接口失败: 获取实例详情");
      return 1;
    }

    std::string refreshed_status =
        InstanceStatusFromBackend(detail_result.instance.instance_status);
    if (!refreshed_status.empty() && refreshed_status != instance->status) {
      if (!db.UpdateInstanceStatusByCode(instance->instance_code, refreshed_status)) {
        output::PrintError("更新本地实例状态失败");
        return 1;
      }
      instance->status = refreshed_status;
    }
  }

  auto domain = db.FindDomainByIdentifier(instance->domain_code);
  std::string domain_name = domain ? domain->name : instance->domain_code;

  std::cout << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
  std::cout << "                      安全域实例详情" << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;

  if (section == "all" || section == "info") {
    output::PrintSectionHeader("基本信息");

    std::vector<std::pair<std::string, std::string>> items = {
        {"实例编号", instance->instance_code},
        {"实例名称", instance->name},
        {"所属安全域", domain_name},
        {"状态", instance->status},
        {"创建者", ResolveDisplayName(db, instance->creator)},
        {"路径", instance->disk_partition},
        {"创建时间", instance->created_at}};
    output::PrintDetailBox("基本信息", items);
  }

  if (section == "all" || section == "whitelist") {
    std::string instance_code = instance->instance_code;
    SyncInstanceApplyAuditsForShow(db, api, token, *instance, 1, "应用白名单申请");
    auto whitelist_audits = db.GetAudits(instance_code, 1);

    for (auto& audit : whitelist_audits) {
      RefreshApplyAuditFromBackend(db, api, token, audit, "应用白名单申请");
    }

    services::AutoSubmitService(db, api).SubmitWhitelistAuditsForShow(
        *instance, domain.get(), whitelist_audits, auto_submit_summary);

    struct WhitelistRow {
      std::string apply_code;
      std::string file_name;
      std::string file_path;
      std::string status;
      std::string apply_time;
    };
    std::vector<WhitelistRow> whitelist_rows;
    for (const auto& audit : whitelist_audits) {
      std::string apply_code = audit.apply_code;
      std::string apply_time = audit.apply_time.empty() ? "-" : audit.apply_time;
      if (audit.file_items.empty()) {
        whitelist_rows.push_back({apply_code, "-", "-", audit.status, apply_time});
        continue;
      }
      const FileItem* main_item = GetWhitelistAuditMainItem(audit);
      if (!main_item) {
        whitelist_rows.push_back({apply_code, "-", "-", audit.status, apply_time});
        continue;
      }
      std::string file_path = main_item->file_path.empty() ? "-" : main_item->file_path;
      std::string file_name =
          main_item->file_name.empty()
              ? (main_item->file_path.empty() ? "-" : utils::GetFileName(main_item->file_path))
              : main_item->file_name;
      whitelist_rows.push_back({apply_code, file_name, file_path, audit.status, apply_time});
    }

    output::PrintSectionHeader("应用白名单");
    std::cout << "(共 " << whitelist_rows.size() << " 个)" << std::endl;

    if (whitelist_rows.empty()) {
      output::PrintInfo("暂无应用白名单。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "应用名称", "路径", "状态", "申请时间"});
      for (size_t i = 0; i < whitelist_rows.size(); ++i) {
        table.AddRow({std::to_string(i + 1), whitelist_rows[i].apply_code,
                      whitelist_rows[i].file_name, whitelist_rows[i].file_path,
                      whitelist_rows[i].status, whitelist_rows[i].apply_time});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "exports") {
    SyncInstanceApplyAuditsForShow(db, api, token, *instance, 2, "导出申请");
    auto exports = db.GetAudits(instance->instance_code, 2);

    for (auto& exp : exports) {
      RefreshApplyAuditFromBackend(db, api, token, exp, "导出申请");
    }

    services::AutoSubmitService(db, api).SubmitExportAuditsForShow(domain.get(), exports,
                                                                   auto_submit_summary);

    output::PrintSectionHeader("文件导出申请");
    std::cout << "(共 " << exports.size() << " 个)" << std::endl;

    if (exports.empty()) {
      output::PrintInfo("暂无文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "文件名称", "文件数量", "文件大小", "状态", "申请时间"});
      for (size_t i = 0; i < exports.size(); ++i) {
        table.AddRow({std::to_string(i + 1), exports[i].apply_code,
                      internal::BuildExportApplyFileNameSummary(exports[i].file_items),
                      std::to_string(exports[i].file_count),
                      output::FormatFileSize(exports[i].total_file_size), exports[i].status,
                      exports[i].apply_time});
      }
      table.Print();
    }
  }

  if ((section == "all" || section == "whitelist" || section == "exports") &&
      auto_submit_summary.HasAttempts()) {
    std::cout << std::endl;
    services::PrintAutoSubmitSummary(auto_submit_summary);
  }

  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "查看实例详情 (dv instance show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance show <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --section <info|whitelist|exports|all>  仅显示指定部分，默认为 all" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  show 会调用 /api/instance/detail 刷新实例状态。" << std::endl;
  std::cout << "  当 section 为 all/whitelist/exports 时，会自动提交尚未提交过的已授权申请。"
            << std::endl;
  std::cout << "  自动提交后会展示本次验证成功和失败的授权列表。" << std::endl;
  std::cout << "  应用白名单按申请编号展示，文件导出申请按申请编号 + 文件编号展示。" << std::endl;
  std::cout << "  结果列表只包含本次实际尝试项，不包含已提交过而被跳过的历史项。" << std::endl;
  std::cout << "  section=info 仅显示基本信息，不会触发自动提交。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance show \"开发实例1\"" << std::endl;
  std::cout << "  dv instance show \"开发实例1\" --section exports" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

int Show(const CommandOptions& options) {
  return ShowCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
