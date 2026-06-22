#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "utils/table_printer.h"

namespace audit_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToStd;

class InstanceDetailCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "instance-detail"; }
  const char* Summary() const override { return "查看实例化申请详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int InstanceDetailCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string instance_code = options.GetPositionalArg(0);
  if (instance_code.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const auto match = FindInstanceByCode(runtime, instance_code);
  if (!match.has_value()) {
    output::PrintError("未找到实例: " + instance_code);
    return cli_support::kNotFoundErrorCode;
  }
  const dscc::InstanceInfo& instance = match->first;
  const dscc::DomainInfo& domain = match->second;

  std::vector<std::pair<std::string, std::string>> items = {
      {"实例编号", ToStd(instance.instance_code)},
      {"实例名称", ToStd(instance.instance_name)},
      {"所属安全域", ToStd(domain.domain_name)},
      {"申请者", ResolveDisplayName(runtime, instance.creator_user_id)},
      {"状态", ToStd(bridge::InstanceStatusText(instance.instance_status))},
      {"磁盘大小", output::FormatFileSize(static_cast<long long>(instance.volumn_size))},
      {"申请时间", ToStd(bridge::FormatTimestamp(instance.created_at))}};
  std::cout << std::endl;
  output::PrintDetailBox("申请详情", items);

  if (!instance.instance_apply_files.isEmpty()) {
    output::PrintSectionHeader("申请文件");
    TablePrinter table;
    table.SetHeaders({"#", "文件名称", "文件大小", "主程序"});
    int index = 1;
    for (const dscc::InstanceApplyFileInfo& file : instance.instance_apply_files) {
      table.AddRow({std::to_string(index++), ToStd(file.file_name),
                    output::FormatFileSize(static_cast<long long>(file.file_size)),
                    file.is_master == 1 ? "是" : "否"});
    }
    table.Print();
  }

  return 0;
}

void InstanceDetailCommand::PrintHelp() const {
  std::cout << "查看实例化申请详情 (dv audit instance-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit instance-detail <实例编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit instance-detail INS_xxx" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeInstanceDetailCommand() {
  return std::make_unique<InstanceDetailCommand>();
}

}  // namespace audit_commands
