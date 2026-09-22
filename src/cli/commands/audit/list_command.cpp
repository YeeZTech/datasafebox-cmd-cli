#include <algorithm>
#include <iostream>
#include <memory>

#include "bridge/argv_whitelist_input.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace audit_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToStd;

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看待审核列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string type_filter = options.GetOption("type", "all");
  const std::string domain_filter = options.GetOption("domain", "");

  if (type_filter != "all" && type_filter != "instance" && type_filter != "whitelist" &&
      type_filter != "export") {
    output::PrintError("审核类型必须是 instance/whitelist/export/all (--type)");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  bridge::OpResult query_status;
  int query_rc = 0;
  QList<dscc::DomainInfo> domains = CreatorDomains(runtime, &query_status);
  if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
    return query_rc;
  }
  if (!domain_filter.empty()) {
    int rc = 0;
    const auto target = cli_support::ResolveDomain(runtime, domain_filter, rc);
    if (!target.has_value()) {
      return rc;
    }
    QList<dscc::DomainInfo> filtered;
    for (const dscc::DomainInfo& domain : domains) {
      if (domain.domain_code == target->domain_code) {
        filtered.append(domain);
      }
    }
    domains = filtered;
  }

  std::cout << std::endl;
  std::cout << "待审核列表" << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;

  if (type_filter == "all" || type_filter == "instance") {
    struct PendingInstance {
      dscc::InstanceInfo instance;
      QString domain_code;
    };
    std::vector<PendingInstance> pending;
    for (const dscc::DomainInfo& domain : domains) {
      const QList<dscc::InstanceInfo> instances =
          runtime.bridge.ListInstances(domain.domain_code, &query_status);
      if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
        return query_rc;
      }
      for (const dscc::InstanceInfo& instance : instances) {
        // 创建失败的实例状态码同样是 0，但后端根本没收到过这条申请，审核它只会
        // 把一个 TMP_I 编号发出去。同 CreatorDomains 跳过创建失败的安全域。
        if (bridge::IsInstanceCreateFailed(instance)) {
          continue;
        }
        if (instance.instance_status == bridge::kInstanceStatusPending) {
          pending.push_back(PendingInstance{instance, domain.domain_code});
        }
      }
    }
    std::sort(pending.begin(), pending.end(),
              [](const PendingInstance& a, const PendingInstance& b) {
                return a.instance.created_at > b.instance.created_at;
              });

    output::PrintSectionHeader("实例化申请");
    std::cout << "(共 " << pending.size() << " 个)" << std::endl;
    if (pending.empty()) {
      output::PrintInfo("暂无待审核的实例化申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "实例编号", "实例名称", "申请者", "申请时间"});
      int index = 1;
      for (const PendingInstance& item : pending) {
        table.AddRow({std::to_string(index++), ToStd(item.instance.instance_code),
                      ToStd(item.instance.instance_name),
                      ResolveDisplayName(runtime, item.instance.creator_user_id),
                      ToStd(bridge::FormatTimestamp(item.instance.created_at))});
      }
      table.Print();
    }
  }

  if (type_filter == "all" || type_filter == "whitelist") {
    struct PendingWhitelist {
      dscc::AuditInfo audit;
      QString domain_code;
      // 细粒度申请里有一行存的是整条命令行；审核人靠它区分同一个程序的多条
      // 授权，只显示程序名等于让人盲签。
      std::string subject;
      bool subject_from_cmdline = false;
    };
    std::vector<PendingWhitelist> pending;
    for (const dscc::DomainInfo& domain : domains) {
      const QList<dscc::AuditInfo> audits =
          runtime.bridge.ListAudits(domain.domain_code, bridge::kApplyTypeWhitelist, &query_status);
      if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
        return query_rc;
      }
      for (const dscc::AuditInfo& audit : audits) {
        if (audit.status != 0) {
          continue;
        }
        // 一条申请可能对应多条文件记录，按申请编号去重。
        auto it =
            std::find_if(pending.begin(), pending.end(), [&audit](const PendingWhitelist& item) {
              return item.audit.apply_code == audit.apply_code;
            });
        if (it == pending.end()) {
          pending.push_back(
              PendingWhitelist{audit, domain.domain_code,
                               audit.file_name.isEmpty() ? "-" : ToStd(audit.file_name), false});
          it = std::prev(pending.end());
        } else if (audit.is_master) {
          it->audit = audit;
          if (!it->subject_from_cmdline) {
            it->subject = audit.file_name.isEmpty() ? "-" : ToStd(audit.file_name);
          }
        }
        QString cmdline;
        int match_mode = 0;
        if (bridge::ParseArgvDisplay(audit.file_name, &cmdline, &match_mode)) {
          it->subject = ToStd(cmdline + QStringLiteral(" [") + bridge::MatchModeText(match_mode) +
                              QStringLiteral("]"));
          it->subject_from_cmdline = true;
        }
      }
    }
    std::sort(pending.begin(), pending.end(),
              [](const PendingWhitelist& a, const PendingWhitelist& b) {
                return a.audit.created_at > b.audit.created_at;
              });

    output::PrintSectionHeader("应用白名单申请");
    std::cout << "(共 " << pending.size() << " 个)" << std::endl;
    if (pending.empty()) {
      output::PrintInfo("暂无待审核的应用白名单申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "应用/命令行", "申请时间", "安全域实例名称"});
      int index = 1;
      for (const PendingWhitelist& item : pending) {
        table.AddRow({std::to_string(index++), ToStd(item.audit.apply_code),
                      ResolveDisplayName(runtime, item.audit.applicant_user_id), item.subject,
                      ToStd(bridge::FormatTimestamp(item.audit.created_at)),
                      ResolveInstanceName(runtime, item.domain_code, item.audit.instance_code)});
      }
      table.Print();
    }
  }

  if (type_filter == "all" || type_filter == "export") {
    struct PendingExport {
      dscc::AuditInfo audit;
      QString domain_code;
    };
    std::vector<PendingExport> pending;
    for (const dscc::DomainInfo& domain : domains) {
      const QList<dscc::AuditInfo> audits =
          runtime.bridge.ListAudits(domain.domain_code, bridge::kApplyTypeExport, &query_status);
      if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
        return query_rc;
      }
      for (const dscc::AuditInfo& audit : audits) {
        if (audit.status == 0) {
          pending.push_back(PendingExport{audit, domain.domain_code});
        }
      }
    }
    std::sort(pending.begin(), pending.end(), [](const PendingExport& a, const PendingExport& b) {
      return a.audit.created_at > b.audit.created_at;
    });

    output::PrintSectionHeader("文件导出申请");
    std::cout << "(共 " << pending.size() << " 个)" << std::endl;
    if (pending.empty()) {
      output::PrintInfo("暂无待审核的文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "文件编号", "申请方", "文件名称", "文件大小", "申请时间",
                        "安全域实例名称"});
      int index = 1;
      for (const PendingExport& item : pending) {
        table.AddRow({std::to_string(index++), ToStd(item.audit.apply_code),
                      item.audit.file_code.isEmpty() ? "-" : ToStd(item.audit.file_code),
                      ResolveDisplayName(runtime, item.audit.applicant_user_id),
                      item.audit.file_name.isEmpty() ? "-" : ToStd(item.audit.file_name),
                      output::FormatFileSize(static_cast<long long>(item.audit.file_size)),
                      ToStd(bridge::FormatTimestamp(item.audit.created_at)),
                      ResolveInstanceName(runtime, item.domain_code, item.audit.instance_code)});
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
  std::cout << "  --domain <安全域编号> 筛选指定安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit list" << std::endl;
  std::cout << "  dv audit list --type instance" << std::endl;
  std::cout << "  dv audit list --domain DOM_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

}  // namespace audit_commands
