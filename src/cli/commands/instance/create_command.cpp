#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "utils/table_printer.h"

namespace instance_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToQ;
using cli_support::ToStd;

class CreateCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "create"; }
  const char* Summary() const override { return "创建安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int CreateCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string domain_id = options.GetOption("d", options.GetOption("domain"));
  const std::string name = options.GetOption("n", options.GetOption("name"));
  const std::string disk = options.GetOption("disk");
  const std::string whitelist = options.GetOption("whitelist", "");

  if (domain_id.empty()) {
    output::PrintError("请提供所属安全域 (-d 或 --domain)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (name.empty()) {
    output::PrintError("请提供实例名称 (-n 或 --name)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (disk.empty()) {
    output::PrintError("请提供磁盘分区块设备路径 (--disk)");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto domain = cli_support::ResolveDomain(runtime, domain_id, rc);
  if (!domain.has_value()) {
    return rc;
  }
  if (bridge::DomainStatusText(*domain) != QStringLiteral("运行中")) {
    output::PrintError("安全域 \"" + ToStd(domain->domain_name) + "\" 不在运行状态，无法创建实例");
    return cli_support::kInvalidStateErrorCode;
  }

  dscc::InstanceInfo info;
  info.domain_code = domain->domain_code;
  info.instance_name = ToQ(name).trimmed();
  info.disk_partition = ToQ(disk).trimmed();
  info.creator_user_id = runtime.session.user_id;

  QString instance_code;
  const bridge::OpResult result =
      runtime.bridge.CreateInstance(info, ToQ(whitelist), &instance_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域实例创建成功！实例需等待安全域创建者审核。");

  std::vector<std::pair<std::string, std::string>> items = {
      {"实例编号", ToStd(instance_code)},
      {"实例名称", name},
      {"所属安全域", ToStd(domain->domain_name)},
      {"状态", "待审核"},
      {"创建者", ResolveDisplayName(runtime, runtime.session.user_id)},
      {"磁盘分区", disk}};
  output::PrintDetailBox("实例详情", items);
  if (!whitelist.empty()) {
    output::PrintInfo("已提交应用白名单申请: " + whitelist);
  }
  return 0;
}

void CreateCommand::PrintHelp() const {
  std::cout << "创建安全域实例 (dv instance create)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance create [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  所属安全域名称、安全域编号或公钥 (必填)" << std::endl;
  std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
  std::cout << "  --disk <设备路径>      独立磁盘分区块设备路径 (必填)" << std::endl;
  std::cout << "  --whitelist <路径>     应用白名单主程序路径" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  --disk 必须是磁盘分区的块设备路径（如 /dev/sdb1），且当前未被挂载或占用。"
            << std::endl;
  std::cout << "  设备将作为 LUKS 加密盘使用，空白盘会在首次启动实例时自动初始化。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" --disk /dev/sdb1"
            << std::endl;
  std::cout << "  dv instance create -d \"财务域\" -n \"财务实例\" --disk /dev/sdc1 "
               "--whitelist /usr/bin/ls"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeCreateCommand() {
  return std::make_unique<CreateCommand>();
}

}  // namespace instance_commands
