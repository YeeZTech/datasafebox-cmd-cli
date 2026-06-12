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

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看待审核列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string type_filter = options.GetOption("type", "all");
  std::string domain_id = options.GetOption("domain", "");

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用审核列表相关后端接口");
      return 1;
    }

    std::map<std::string, DomainInstance> instance_cache;
    std::set<std::string> detail_attempted_instance_codes;
    std::set<std::string> warned_instance_codes;
    WarmCreatorDomainsAndInstancesForAuditList(db, api, token, current_user, instance_cache);

    if (type_filter == "all" || type_filter == "instance" || type_filter == "export" ||
        type_filter == "whitelist") {
      std::string sync_error;
      if (!SyncPendingInstancesFromAuditApi(db, api, token, current_user, instance_cache,
                                            sync_error)) {
        output::PrintError(sync_error);
        return 1;
      }
    }

    if (type_filter == "all" || type_filter == "whitelist") {
      std::string sync_error;
      if (!SyncPendingApplyAuditsFromAuditApi(db, api, token, 1, "应用白名单申请", current_user,
                                              instance_cache, detail_attempted_instance_codes,
                                              warned_instance_codes, sync_error)) {
        output::PrintError(sync_error);
        return 1;
      }
    }

    if (type_filter == "all" || type_filter == "export") {
      std::string sync_error;
      if (!SyncPendingApplyAuditsFromAuditApi(db, api, token, 2, "文件导出申请", current_user,
                                              instance_cache, detail_attempted_instance_codes,
                                              warned_instance_codes, sync_error)) {
        output::PrintError(sync_error);
        return 1;
      }
    }
  }

  std::cout << std::endl;
  std::cout << "待审核列表" << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;

  // Instance audit list
  if (type_filter == "all" || type_filter == "instance") {
    auto pending_instances = db.GetPendingInstances(current_user);

    // Filter by domain if specified
    if (!domain_id.empty()) {
      auto domain = db.FindDomainByIdentifier(domain_id);
      if (domain) {
        std::vector<DomainInstance> filtered;
        for (const auto& inst : pending_instances) {
          if (inst.domain_code == domain->domain_code) {
            filtered.push_back(inst);
          }
        }
        pending_instances = filtered;
      }
    }

    output::PrintSectionHeader("实例化申请");
    std::cout << "(共 " << pending_instances.size() << " 个)" << std::endl;

    if (pending_instances.empty()) {
      output::PrintInfo("暂无待审核的实例化申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "实例编号", "实例名称", "申请者", "申请时间"});

      int idx = 1;
      for (const auto& inst : pending_instances) {
        table.AddRow({std::to_string(idx++), inst.instance_code, inst.name,
                      ResolveDisplayName(db, inst.creator), inst.created_at});
      }
      table.Print();
    }
  }

  // Process whitelist audit list
  if (type_filter == "all" || type_filter == "whitelist") {
    auto pending_whitelists = db.GetPendingApplyAuditsForCreator(current_user, 1);

    // Filter by domain if specified
    if (!domain_id.empty()) {
      auto domain = db.FindDomainByIdentifier(domain_id);
      if (domain) {
        std::vector<Audit> filtered;
        for (const auto& audit : pending_whitelists) {
          if (audit.domain_code == domain->domain_code) {
            filtered.push_back(audit);
          }
        }
        pending_whitelists = filtered;
      }
    }

    output::PrintSectionHeader("应用白名单申请");
    std::cout << "(共 " << pending_whitelists.size() << " 个)" << std::endl;

    if (pending_whitelists.empty()) {
      output::PrintInfo("暂无待审核的应用白名单申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "应用名称", "申请时间", "安全域实例名称"});

      int idx = 1;
      for (const auto& audit : pending_whitelists) {
        std::string app_name = "-";
        if (!audit.file_items.empty()) {
          const auto& main_item = audit.file_items.front();
          app_name =
              main_item.file_name.empty()
                  ? (main_item.file_path.empty() ? "-" : utils::GetFileName(main_item.file_path))
                  : main_item.file_name;
        }
        std::string instance_name = "-";
        auto instance = db.GetDomainInstance(audit.instance_code);
        if (instance && !instance->name.empty()) {
          instance_name = instance->name;
        }

        table.AddRow({std::to_string(idx++), audit.apply_code,
                      ResolveDisplayName(db, audit.applicant), app_name, audit.apply_time,
                      instance_name});
      }
      table.Print();
    }
  }

  // Export audit list
  if (type_filter == "all" || type_filter == "export") {
    auto pending_exports = db.GetPendingApplyAuditsForCreator(current_user, 2);

    // Filter by domain if specified
    if (!domain_id.empty()) {
      auto domain = db.FindDomainByIdentifier(domain_id);
      if (domain) {
        std::vector<Audit> filtered;
        for (const auto& exp : pending_exports) {
          if (exp.domain_code == domain->domain_code) {
            filtered.push_back(exp);
          }
        }
        pending_exports = filtered;
      }
    }

    output::PrintSectionHeader("文件导出申请");
    struct ExportAuditRow {
      std::string apply_code;
      std::string file_code;
      std::string applicant;
      std::string file_name;
      std::string file_size;
      std::string apply_time;
      std::string instance_name;
    };

    std::vector<ExportAuditRow> export_rows;
    for (const auto& exp : pending_exports) {
      std::string instance_name = "-";
      auto instance = db.GetDomainInstance(exp.instance_code);
      if (instance && !instance->name.empty()) {
        instance_name = instance->name;
      }

      for (const auto& item : exp.file_items) {
        if (!export_audit_utils::IsPendingFileStatus(item.status)) {
          continue;
        }
        export_rows.push_back({exp.apply_code, item.file_code.empty() ? "-" : item.file_code,
                               ResolveDisplayName(db, exp.applicant), DisplayFileName(item),
                               output::FormatFileSize(item.file_size), exp.apply_time,
                               instance_name});
      }
    }

    std::cout << "(共 " << export_rows.size() << " 个)" << std::endl;

    if (export_rows.empty()) {
      output::PrintInfo("暂无待审核的文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "文件编号", "申请方", "文件名称", "文件大小", "申请时间",
                        "安全域实例名称"});

      int idx = 1;
      for (const auto& row : export_rows) {
        table.AddRow({std::to_string(idx++), row.apply_code, row.file_code, row.applicant,
                      row.file_name, row.file_size, row.apply_time, row.instance_name});
      }
      table.Print();
    }
  }

  return 0;
}

void ListCommand::PrintHelp() const {
  std::cout << "查看待审核列表 (dv audit list)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit list [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --type <类型>     审核类型: instance/whitelist/export/all (默认: all)"
            << std::endl;
  std::cout << "  --domain <安全域> 筛选指定安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit list" << std::endl;
  std::cout << "  dv audit list --type instance" << std::endl;
  std::cout << "  dv audit list --domain \"研发数据域\"" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

int List(const CommandOptions& options) {
  return ListCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace audit_commands
