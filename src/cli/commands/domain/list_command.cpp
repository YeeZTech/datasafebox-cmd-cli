#include <algorithm>
#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace domain_commands {
namespace {

using cli_support::ToStd;

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看安全域列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string status_filter = options.GetOption("status", "");
  const bool show_archived = options.HasOption("archived");

  if (!status_filter.empty() && status_filter != "running" && status_filter != "closed") {
    output::PrintError("状态筛选必须是 running 或 closed (--status)");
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
  std::sort(domains.begin(), domains.end(),
            [](const dscc::DomainInfo& a, const dscc::DomainInfo& b) {
              return a.created_at > b.created_at;
            });

  QList<dscc::DomainInfo> filtered;
  for (const dscc::DomainInfo& domain : domains) {
    // 归档是独立的视图划分：默认只展示未归档；--archived 只展示已归档。
    if ((domain.is_archived != 0) != show_archived) {
      continue;
    }
    const QString status = bridge::DomainStatusText(domain);
    if (status_filter == "running" && status != QStringLiteral("运行中")) {
      continue;
    }
    if (status_filter == "closed" && status != QStringLiteral("已关闭")) {
      continue;
    }
    filtered.append(domain);
  }

  std::cout << std::endl;
  std::cout << (show_archived ? "已归档安全域列表" : "安全域列表") << " (共 " << filtered.size()
            << " 个)" << std::endl;

  if (filtered.isEmpty()) {
    output::PrintInfo("暂无安全域数据。");
    return 0;
  }

  const bool json = options.format == "json";
  TablePrinter table;
  // 域类型等机器消费字段仅加在 JSON 输出，表格展示保持不变。
  std::vector<std::string> headers = {"#", "安全域编号", "名称", "公钥", "状态", "创建时间"};
  if (json) {
    headers.push_back("域类型");
  }
  table.SetHeaders(headers);

  int index = 1;
  for (const dscc::DomainInfo& domain : filtered) {
    std::vector<std::string> row = {std::to_string(index++),
                                    ToStd(domain.domain_code),
                                    ToStd(domain.domain_name),
                                    ToStd(domain.domain_pub_key),
                                    ToStd(bridge::DomainStatusText(domain)),
                                    ToStd(bridge::FormatTimestamp(domain.created_at))};
    if (json) {
      row.push_back(std::to_string(domain.domain_type));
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
  std::cout << "查看安全域列表 (dv domain list)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain list [选项]" << std::endl;
  std::cout << "说明: 展示我创建的安全域，以及他人创建但共享给我的安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --status <状态>  按状态筛选: running/closed" << std::endl;
  std::cout << "  --archived       查看已归档的安全域" << std::endl;
  std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain list" << std::endl;
  std::cout << "  dv domain list --status running" << std::endl;
  std::cout << "  dv domain list --archived" << std::endl;
  std::cout << "  dv domain list --format json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

}  // namespace domain_commands
