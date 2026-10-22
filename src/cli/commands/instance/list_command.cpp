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

// 不筛选 / 只看创建失败。都是负数，与 instance_status 的取值域（0..3）不重叠。
//
// "创建失败"不是 instance_status 的一个取值——同步失败的记录状态码仍是 0，
// 所以它没法用状态码表示，只能单列一个哨兵。这里刻意不改成按展示文案比对：
// 文案是给人看的，改一次措辞就会静默改掉筛选行为。
constexpr int kStatusFilterNone = -1;
constexpr int kStatusFilterCreateFailed = -2;

// --status 别名 -> 实例状态码（0 待审核 / 1 已授权 / 2 已拒绝 / 3 运行中），
// 外加 failed（创建失败）。
bool ResolveStatusFilter(const std::string& status, int* code) {
  if (status.empty()) {
    *code = kStatusFilterNone;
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
  } else if (status == "failed") {
    *code = kStatusFilterCreateFailed;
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

  int status_code = kStatusFilterNone;
  if (!ResolveStatusFilter(status_filter, &status_code)) {
    output::PrintError("状态筛选必须是 pending/authorized/rejected/running/failed (--status)");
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
      // 创建失败的记录不进任何一个正常状态桶——它的状态码是 0，不过滤掉就会被
      // --status pending 当成一条待审申请列出来。同 dv domain list 的处理。
      const bool create_failed = bridge::IsInstanceCreateFailed(instance);
      if (status_code == kStatusFilterCreateFailed) {
        if (!create_failed) {
          continue;
        }
      } else if (status_code >= 0 && (create_failed || instance.instance_status !=
                                                           static_cast<uint32_t>(status_code))) {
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
    headers.insert(headers.end(),
                   {"所属安全域编号", "状态码", "域类型", "挂载点", "已挂载", "本机可用",
                    "storage_mode", "directory_path", "access_active", "directory_available"});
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
      row.push_back(ToStd(instance.mount_point));
      row.push_back(running && instance.mounted ? "true" : "false");
      // 数据卷在不在本机。和"已挂载"正交：后者说挂上了没有，前者说能不能挂。
      row.push_back(bridge::IsInstanceLocallyAvailable(instance) ? "true" : "false");
      row.push_back(instance.storage_mode == dscc::InstanceStorageMode::kDirectory
                        ? "directory"
                        : "encrypted_device");
      row.push_back(ToStd(instance.directory_path));
      row.push_back(instance.access_active ? "true" : "false");
      row.push_back(instance.directory_available ? "true" : "false");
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
  std::cout << "  --status <状态>        按状态筛选: "
               "pending/authorized/rejected/running/failed"
            << std::endl;
  std::cout << "  --format <格式>        输出格式: table/json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

}  // namespace instance_commands
