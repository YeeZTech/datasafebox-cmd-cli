#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "cli/domain_commands.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::ChooseCreator;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::PayerFromPayType;

namespace domain_commands {
namespace {

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "查看安全域详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string section = options.GetOption("section", "all");
  std::string current_user = auth_commands::GetCurrentUser();

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  std::string token;

  // Probe backend /api/domain/detail and backfill local cache with complete
  // metadata when available.
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto user_info = db.GetUserByAuthUserId(current_user);
    if (user_info) {
      token = user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (!token.empty() && !domain_code.empty()) {
      auto detail_result = api.DetailDomainInfo(token, domain_code);
      if (detail_result.ok) {
        MergeDomainDetailFromBackend(detail.get(), detail_result, current_user);
        db.UpsertDomainCache(*detail);
      } else if (detail_result.result_code == 403) {
        output::PrintError(detail_result.result_desc.empty() ? "无权限查看该安全域"
                                                             : detail_result.result_desc);
        return 1;
      }
    }
  }

  bool is_creator = (detail->creator == current_user);
  if (!is_creator) {
    section = "info";
  }

  bool needs_instance_sync = is_creator && (section == "all" || section == "instances" ||
                                            section == "whitelist" || section == "exports");
  if (needs_instance_sync && api.Enabled() && !token.empty() && !detail->domain_code.empty()) {
    auto instance_list_result = api.ListDomainInstances(token, detail->domain_code, 1, -1);
    if (instance_list_result.ok) {
      MergeDomainInstancesFromBackend(db, detail.get(), instance_list_result.instances);
    } else {
      std::string warning = "调用 /api/instance/list 失败，使用本地实例缓存";
      if (!instance_list_result.error.empty()) {
        warning += ": " + instance_list_result.error;
      }
      output::PrintWarning(warning);
    }
  }

  std::map<std::string, std::string> instance_names;
  for (const auto& instance : detail->instances) {
    instance_names[instance.instance_code] = instance.name.empty() ? "-" : instance.name;
  }

  std::vector<DomainWhitelistRow> whitelist_rows;
  std::vector<DomainExportRow> export_rows;
  bool show_whitelist_section = is_creator && (section == "all" || section == "whitelist");
  bool show_export_section = is_creator && (section == "all" || section == "exports");
  if (show_whitelist_section || show_export_section) {
    bool whitelist_loaded_from_backend = false;
    bool exports_loaded_from_backend = false;
    if (api.Enabled() && !token.empty() && !detail->domain_code.empty()) {
      if (show_whitelist_section) {
        auto whitelist_result = api.ListInstanceApplies(token, 1, detail->domain_code, 1, -1);
        if (whitelist_result.ok) {
          whitelist_rows = BuildWhitelistRowsFromBackend(db, whitelist_result.items);
          whitelist_loaded_from_backend = true;
        }
      }

      if (show_export_section) {
        auto export_result = api.ListInstanceApplies(token, 2, detail->domain_code, 1, -1);
        if (export_result.ok) {
          export_rows = BuildExportRowsFromBackend(db, export_result.items);
          exports_loaded_from_backend = true;
        }
      }
    }

    if (show_whitelist_section && !whitelist_loaded_from_backend) {
      whitelist_rows = BuildWhitelistRowsFromLocal(db, *detail, instance_names);
    }
    if (show_export_section && !exports_loaded_from_backend) {
      export_rows = BuildExportRowsFromLocal(db, *detail, instance_names);
    }
  }

  std::cout << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
  std::cout << "                        安全域详情" << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;

  // Basic info section
  if (section == "all" || section == "info") {
    output::PrintSectionHeader("基本信息");

    std::string display_domain_code =
        detail->domain_code.empty() ? detail->public_key : detail->domain_code;

    std::vector<std::pair<std::string, std::string>> items = {
        {"安全域编号", display_domain_code},
        {"名称", detail->name},
        {"公钥", detail->public_key},
        {"创建者", ResolveDisplayName(db, detail->creator)},
        {"状态", detail->status},
        {"费用承担方", utils::PayerToDisplay(detail->payer)},
        {"创建时间", detail->created_at},
        {"描述", detail->description.empty() ? "-" : detail->description}};
    output::PrintDetailBox("基本信息", items);
  }

  // Visible users section (creator only)
  if (section == "all" || section == "users") {
    output::PrintSectionHeader("可见用户列表");
    std::cout << "(共 " << detail->visible_users.size() << " 人)" << std::endl;

    if (detail->visible_users.empty()) {
      output::PrintInfo("暂无可见用户。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "认证用户名"});
      int idx = 1;
      for (const auto& user : detail->visible_users) {
        table.AddRow({std::to_string(idx++), ResolveDisplayName(db, user.auth_user_id)});
      }
      table.Print();
    }
  }

  // Instances section (creator only)
  if (section == "all" || section == "instances") {
    auto instances = detail->instances;

    output::PrintSectionHeader("安全域实例列表");
    std::cout << "(共 " << instances.size() << " 个)" << std::endl;

    if (instances.empty()) {
      output::PrintInfo("暂无安全域实例。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "实例编号", "实例名称", "状态", "创建时间"});
      int idx = 1;
      for (const auto& inst : instances) {
        table.AddRow(
            {std::to_string(idx++), inst.instance_code, inst.name, inst.status, inst.created_at});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "whitelist") {
    output::PrintSectionHeader("应用白名单列表");
    std::cout << "(共 " << whitelist_rows.size() << " 个)" << std::endl;

    if (whitelist_rows.empty()) {
      output::PrintInfo("暂无应用白名单。");
    } else {
      TablePrinter table;
      table.SetHeaders(
          {"#", "申请编号", "申请方", "应用名称", "状态", "申请时间", "安全域实例名称"});
      for (size_t i = 0; i < whitelist_rows.size(); ++i) {
        const auto& row = whitelist_rows[i];
        table.AddRow({std::to_string(i + 1), row.apply_code, row.applicant, row.app_name,
                      row.status, row.apply_time, row.instance_name});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "exports") {
    output::PrintSectionHeader("文件导出列表");
    std::cout << "(共 " << export_rows.size() << " 个)" << std::endl;

    if (export_rows.empty()) {
      output::PrintInfo("暂无文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "文件名称", "文件大小", "状态", "申请时间",
                        "安全域实例名称"});
      for (size_t i = 0; i < export_rows.size(); ++i) {
        const auto& row = export_rows[i];
        table.AddRow({std::to_string(i + 1), row.apply_code, row.applicant, row.file_name,
                      row.file_size, row.status, row.apply_time, row.instance_name});
      }
      table.Print();
    }
  }

  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "查看安全域详情 (dv domain show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain show <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout
      << "  --section <部分>  显示部分: info/users/instances/whitelist/exports/all (默认: all)"
      << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain show \"研发数据域\"" << std::endl;
  std::cout << "  dv domain show \"研发数据域\" --section users" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

int Show(const CommandOptions& options) {
  return ShowCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
