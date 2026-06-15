#include <algorithm>
#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "utils/table_printer.h"

namespace domain_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToStd;

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "查看安全域详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string section = options.GetOption("section", "all");

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto detail = cli_support::ResolveDomain(runtime, identifier, rc);
  if (!detail.has_value()) {
    return rc;
  }

  if (section == "all" || section == "info") {
    std::vector<std::pair<std::string, std::string>> items = {
        {"安全域编号", ToStd(detail->domain_code)},
        {"名称", ToStd(detail->domain_name)},
        {"公钥", ToStd(detail->domain_pub_key)},
        {"状态", ToStd(bridge::DomainStatusText(*detail))},
        {"是否归档", detail->is_archived != 0 ? "是" : "否"},
        {"创建者", ResolveDisplayName(runtime, detail->creator_user_id)},
        {"费用承担方", ToStd(bridge::PayerText(detail->pay_type))},
        {"创建时间", ToStd(bridge::FormatTimestamp(detail->created_at))},
        {"描述", detail->remarks.isEmpty() ? "-" : ToStd(detail->remarks)}};
    std::cout << std::endl;
    output::PrintDetailBox("基本信息", items);
  }

  if (section == "all" || section == "users") {
    output::PrintSectionHeader("可见用户");
    if (detail->visible_users.isEmpty()) {
      output::PrintInfo("暂无可见用户。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "认证用户名"});
      int index = 1;
      for (const dscc::VisibleUserInfo& user : detail->visible_users) {
        QString name = user.auth_user_name.trimmed();
        if (name.isEmpty()) {
          name = user.display_name.trimmed();
        }
        if (name.isEmpty()) {
          name = user.account.trimmed();
        }
        if (name.isEmpty()) {
          name = user.auth_user_id;
        }
        table.AddRow({std::to_string(index++), ToStd(name)});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "instances") {
    QList<dscc::InstanceInfo> instances = runtime.bridge.ListInstances(detail->domain_code);
    std::sort(instances.begin(), instances.end(),
              [](const dscc::InstanceInfo& a, const dscc::InstanceInfo& b) {
                return a.created_at > b.created_at;
              });
    output::PrintSectionHeader("实例");
    if (instances.isEmpty()) {
      output::PrintInfo("暂无实例。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "实例编号", "实例名称", "状态", "创建时间"});
      int index = 1;
      for (const dscc::InstanceInfo& instance : instances) {
        table.AddRow({std::to_string(index++), ToStd(instance.instance_code),
                      ToStd(instance.instance_name),
                      ToStd(bridge::InstanceStatusText(instance.instance_status)),
                      ToStd(bridge::FormatTimestamp(instance.created_at))});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "whitelist") {
    QList<dscc::AuditInfo> audits =
        runtime.bridge.ListAudits(detail->domain_code, bridge::kApplyTypeWhitelist);
    std::sort(audits.begin(), audits.end(), [](const dscc::AuditInfo& a, const dscc::AuditInfo& b) {
      return a.created_at > b.created_at;
    });
    output::PrintSectionHeader("应用白名单申请");
    if (audits.isEmpty()) {
      output::PrintInfo("暂无应用白名单申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "应用名称", "状态", "申请时间"});
      int index = 1;
      for (const dscc::AuditInfo& audit : audits) {
        table.AddRow({std::to_string(index++), ToStd(audit.apply_code),
                      ResolveDisplayName(runtime, audit.applicant_user_id),
                      audit.file_name.isEmpty() ? "-" : ToStd(audit.file_name),
                      ToStd(bridge::AuditStatusText(audit.status)),
                      ToStd(bridge::FormatTimestamp(audit.created_at))});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "exports") {
    QList<dscc::AuditInfo> audits =
        runtime.bridge.ListAudits(detail->domain_code, bridge::kApplyTypeExport);
    std::sort(audits.begin(), audits.end(), [](const dscc::AuditInfo& a, const dscc::AuditInfo& b) {
      return a.created_at > b.created_at;
    });
    output::PrintSectionHeader("文件导出申请");
    if (audits.isEmpty()) {
      output::PrintInfo("暂无文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "文件名称", "文件大小", "状态", "申请时间"});
      int index = 1;
      for (const dscc::AuditInfo& audit : audits) {
        table.AddRow({std::to_string(index++), ToStd(audit.apply_code),
                      ResolveDisplayName(runtime, audit.applicant_user_id),
                      audit.file_name.isEmpty() ? "-" : ToStd(audit.file_name),
                      output::FormatFileSize(static_cast<long long>(audit.file_size)),
                      ToStd(bridge::AuditStatusText(audit.status)),
                      ToStd(bridge::FormatTimestamp(audit.created_at))});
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
  std::cout << "  --section <部分>  显示部分: info/users/instances/whitelist/exports/all"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain show \"研发数据域\"" << std::endl;
  std::cout << "  dv domain show \"研发数据域\" --section users" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

}  // namespace domain_commands
