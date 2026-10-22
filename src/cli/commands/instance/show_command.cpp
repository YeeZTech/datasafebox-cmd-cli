#include <algorithm>
#include <iostream>
#include <memory>
#include <vector>

#include "bridge/argv_whitelist_input.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace instance_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToStd;

class ShowCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "show"; }
  const char* Summary() const override { return "查看实例详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ShowCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string section = options.GetOption("section", "all");

  if (identifier.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto instance = ResolveInstance(runtime, identifier, rc);
  if (!instance.has_value()) {
    return rc;
  }

  QString domain_name = instance->domain_code;
  const auto domain = runtime.bridge.DetailDomain(instance->domain_code);
  if (domain.has_value()) {
    domain_name = domain->domain_name;
  }

  const bool directory = instance->storage_mode == dscc::InstanceStorageMode::kDirectory;
  if (section == "all" || section == "info") {
    std::vector<std::pair<std::string, std::string>> items = {
        {"实例编号", ToStd(instance->instance_code)},
        {"实例名称", ToStd(instance->instance_name)},
        {"所属安全域", ToStd(domain_name)},
        {"状态", InstanceStatusDisplayText(*instance)},
        {"创建者", ResolveDisplayName(runtime, instance->creator_user_id)},
        {"存储模式", directory ? "目录（仅本机访问控制，无 LUKS 加密）" : "加密磁盘"},
        {directory ? "配置目录" : "磁盘分区",
         ToStd(directory ? instance->directory_path : instance->disk_partition)},
        {"授权期限", FormatExpireAt(instance->expire_at)},
        {"创建时间", ToStd(bridge::FormatTimestamp(instance->created_at))}};
    if (instance->instance_status == bridge::kInstanceStatusRunning) {
      const std::string code = ToStd(instance->instance_code);
      // 挂载点、是否挂载、数据卷在不在本机，都由守护进程按 CoreLib 的约定算好下发。
      // 没挂载时给的下一步动作要看原因：盘不在本机时叫用户去 start 只会白跑一趟。
      std::string mount_text;
      if (directory) {
        mount_text = instance->directory_available
                         ? (instance->access_active
                                ? "本机访问控制已启用"
                                : "访问控制未恢复（可执行 dv instance start " + code + "）")
                         : ToStd(bridge::InstanceLocalityReasonText(*instance));
      } else if (instance->mounted) {
        mount_text = ToStd(instance->mount_point);
      } else if (!bridge::IsInstanceLocallyAvailable(*instance)) {
        mount_text = "未挂载（" + ToStd(bridge::InstanceLocalityReasonText(*instance)) + "）";
      } else {
        mount_text = "未挂载（可执行 dv instance start " + code + " 恢复）";
      }
      items.insert(items.begin() + 4, {directory ? "访问控制" : "挂载点", mount_text});
    }
    std::cout << std::endl;
    output::PrintDetailBox("基本信息", items);
  }

  if (section == "all" || section == "whitelist") {
    QList<dscc::AuditInfo> audits =
        runtime.bridge.ListAudits(instance->domain_code, bridge::kApplyTypeWhitelist);
    std::sort(audits.begin(), audits.end(), [](const dscc::AuditInfo& a, const dscc::AuditInfo& b) {
      return a.created_at > b.created_at;
    });
    output::PrintSectionHeader("应用白名单申请");
    // 一条申请展开成多行（主程序、命令行本身、被锁定的参数文件、ldd 依赖），
    // 这里一条申请只占一行：主程序行给状态与时限，命令行那一行给展示主体。
    struct WhitelistRow {
      QString apply_code;
      dscc::AuditInfo head;  // 主程序行，没有就退回该申请的第一行
      std::string subject;
      bool subject_from_cmdline = false;
    };
    std::vector<WhitelistRow> rows;
    for (const dscc::AuditInfo& audit : audits) {
      if (audit.instance_code != instance->instance_code) {
        continue;
      }
      auto it = std::find_if(rows.begin(), rows.end(), [&audit](const WhitelistRow& row) {
        return row.apply_code == audit.apply_code;
      });
      if (it == rows.end()) {
        rows.push_back(WhitelistRow{audit.apply_code, audit,
                                    audit.file_name.isEmpty() ? "-" : ToStd(audit.file_name),
                                    false});
        it = std::prev(rows.end());
      } else if (audit.is_master) {
        // 主程序行才是整单的状态与时限来源；它不一定第一个到。
        it->head = audit;
        if (!it->subject_from_cmdline) {
          it->subject = audit.file_name.isEmpty() ? "-" : ToStd(audit.file_name);
        }
      }
      // 细粒度条目的 file_name 存的是整条命令行（后端只有这一列放得下它），
      // 按命令行展示才说得清到底批了什么。
      QString cmdline;
      int match_mode = 0;
      if (bridge::ParseArgvDisplay(audit.file_name, &cmdline, &match_mode)) {
        it->subject = ToStd(cmdline + QStringLiteral(" [") + bridge::MatchModeText(match_mode) +
                            QStringLiteral("]"));
        it->subject_from_cmdline = true;
      }
    }
    if (rows.empty()) {
      output::PrintInfo("暂无应用白名单申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "应用/命令行", "状态", "有效期至", "申请时间"});
      int index = 1;
      for (const WhitelistRow& row : rows) {
        table.AddRow({std::to_string(index++), ToStd(row.apply_code), row.subject,
                      ToStd(bridge::AuditStatusText(row.head.status)),
                      FormatExpireAt(row.head.expire_at),
                      ToStd(bridge::FormatTimestamp(row.head.created_at))});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "exports") {
    QList<dscc::AuditInfo> audits =
        runtime.bridge.ListAudits(instance->domain_code, bridge::kApplyTypeExport);
    std::sort(audits.begin(), audits.end(), [](const dscc::AuditInfo& a, const dscc::AuditInfo& b) {
      return a.created_at > b.created_at;
    });
    output::PrintSectionHeader("文件导出申请");
    bool any = false;
    TablePrinter table;
    // 导出申请没有时限，不再有"有效期至"可展示。
    table.SetHeaders({"#", "申请编号", "文件名称", "文件大小", "状态", "申请时间"});
    int index = 1;
    for (const dscc::AuditInfo& audit : audits) {
      if (audit.instance_code != instance->instance_code) {
        continue;
      }
      any = true;
      table.AddRow({std::to_string(index++), ToStd(audit.apply_code),
                    audit.file_name.isEmpty() ? "-" : ToStd(audit.file_name),
                    output::FormatFileSize(static_cast<long long>(audit.file_size)),
                    ToStd(bridge::AuditStatusText(audit.status)),
                    ToStd(bridge::FormatTimestamp(audit.created_at))});
    }
    if (any) {
      table.Print();
    } else {
      output::PrintInfo("暂无文件导出申请。");
    }
  }

  return 0;
}

void ShowCommand::PrintHelp() const {
  std::cout << "查看实例详情 (dv instance show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance show <实例编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --section <部分>  显示部分: info/whitelist/exports/all" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeShowCommand() { return std::make_unique<ShowCommand>(); }

}  // namespace instance_commands
