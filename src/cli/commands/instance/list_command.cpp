#include <algorithm>
#include <iostream>
#include <memory>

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

// --status 别名 -> 实例状态码（0 待审核 / 1 已授权 / 2 已拒绝 / 3 运行中）。
bool ResolveStatusFilter(const std::string& status, int* code) {
  if (status.empty()) {
    *code = -1;
    return true;
  }
  if (status == "pending") {
    *code = bridge::kInstanceStatusPending;
  } else if (status == "authorized") {
    *code = bridge::kInstanceStatusApproved;
  } else if (status == "rejected") {
    *code = bridge::kInstanceStatusRejected;
  } else if (status == "running") {
    *code = bridge::kInstanceStatusRunning;
  } else {
    return false;
  }
  return true;
}

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看实例列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string domain_id = options.GetOption("d", options.GetOption("domain", ""));
  const std::string status_filter = options.GetOption("status", "");

  int status_code = -1;
  if (!ResolveStatusFilter(status_filter, &status_code)) {
    output::PrintError("状态筛选必须是 pending/authorized/rejected/running (--status)");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  bridge::OpResult query_status;
  QList<dscc::DomainInfo> domains = runtime.bridge.ListDomains(&query_status);
  int query_rc = 0;
  if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
    return query_rc;
  }
  QString domain_filter;
  if (!domain_id.empty()) {
    int rc = 0;
    const auto domain = cli_support::ResolveDomain(runtime, domain_id, rc);
    if (!domain.has_value()) {
      return rc;
    }
    domain_filter = domain->domain_code;
  }

  QList<dscc::InstanceInfo> instances;
  for (const dscc::DomainInfo& domain : domains) {
    if (!domain_filter.isEmpty() && domain.domain_code != domain_filter) {
      continue;
    }
    const QList<dscc::InstanceInfo> domain_instances =
        runtime.bridge.ListInstances(domain.domain_code, &query_status);
    if (!cli_support::CheckQueryStatus(query_status, &query_rc)) {
      return query_rc;
    }
    for (const dscc::InstanceInfo& instance : domain_instances) {
      // 默认只展示当前账号创建的实例。
      if (instance.creator_user_id.trimmed() != runtime.session.user_id.trimmed()) {
        continue;
      }
      if (status_code >= 0 && instance.instance_status != static_cast<uint32_t>(status_code)) {
        continue;
      }
      instances.append(instance);
    }
  }

  std::sort(instances.begin(), instances.end(),
            [](const dscc::InstanceInfo& a, const dscc::InstanceInfo& b) {
              return a.created_at > b.created_at;
            });

  std::cout << std::endl;
  std::cout << "安全域实例列表 (共 " << instances.size() << " 个)" << std::endl;
  if (instances.isEmpty()) {
    output::PrintInfo("暂无安全域实例。");
    return 0;
  }

  const bool json = options.format == "json";
  TablePrinter table;
  // 编号/状态码/域类型/挂载点等机器消费字段仅加在 JSON 输出，表格展示保持不变。
  std::vector<std::string> headers = {"#",    "安全域实例编号", "实例名称", "所属安全域",
                                      "状态", "授权期限",       "创建时间"};
  if (json) {
    headers.insert(headers.end(), {"所属安全域编号", "状态码", "域类型", "挂载点", "已挂载"});
  }
  table.SetHeaders(headers);
  int index = 1;
  for (const dscc::InstanceInfo& instance : instances) {
    QString domain_name = instance.domain_code;
    uint32_t domain_type = 0;
    for (const dscc::DomainInfo& domain : domains) {
      if (domain.domain_code == instance.domain_code) {
        domain_name = domain.domain_name;
        domain_type = domain.domain_type;
        break;
      }
    }
    // 状态列按实测挂载展示："运行中（未挂载）"= 重启后割裂，可 start 恢复。
    std::vector<std::string> row = {std::to_string(index++),
                                    ToStd(instance.instance_code),
                                    ToStd(instance.instance_name),
                                    ToStd(domain_name),
                                    InstanceStatusDisplayText(instance),
                                    FormatExpireAt(instance.expire_at),
                                    ToStd(bridge::FormatTimestamp(instance.created_at))};
    if (json) {
      const bool running = instance.instance_status == bridge::kInstanceStatusRunning;
      row.push_back(ToStd(instance.domain_code));
      row.push_back(std::to_string(instance.instance_status));
      row.push_back(std::to_string(domain_type));
      row.push_back(running ? "/mnt/" + ToStd(instance.instance_code) : "");
      row.push_back(running && IsInstanceMounted(ToStd(instance.instance_code)) ? "true" : "false");
    }
    table.AddRow(row);
  }

  if (json) {
    table.PrintJson();
  } else {
    table.Print();
  }
  return 0;
}

void ListCommand::PrintHelp() const {
  std::cout << "查看实例列表 (dv instance list)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance list [选项]" << std::endl;
  std::cout << "说明: 默认只展示当前账号创建的安全域实例" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -d, --domain <安全域编号>  筛选指定安全域" << std::endl;
  std::cout << "  --status <状态>        按状态筛选: pending/authorized/rejected/running"
            << std::endl;
  std::cout << "  --format <格式>        输出格式: table/json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

}  // namespace instance_commands
