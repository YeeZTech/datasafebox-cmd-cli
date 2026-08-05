#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace audit_commands {
namespace {

using cli_support::ToStd;

class AuditInstanceCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "instance"; }
  const char* Summary() const override { return "审核实例化申请"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AuditInstanceCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string instance_code = options.GetPositionalArg(0);
  const std::string action = options.GetOption("action");

  if (instance_code.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }
  bool approved = false;
  if (!ParseAuditAction(action, &approved)) {
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const auto match = FindInstanceByCode(runtime, instance_code);
  if (!match.has_value()) {
    output::PrintError("未找到实例: " + instance_code + "（仅安全域创建者可审核实例化申请）");
    return cli_support::kNotFoundErrorCode;
  }
  const dscc::InstanceInfo& instance = match->first;
  const dscc::DomainInfo& domain = match->second;

  // 创建失败的实例状态码同样是 0，会直接通过下面那道"是否待审核"的判断，于是
  // 把一个后端根本不认识的 TMP_I 编号发去审核。必须先单独挡掉。
  if (bridge::IsInstanceCreateFailed(instance)) {
    output::PrintError("实例 \"" + ToStd(instance.instance_name) +
                       "\" 处于创建失败状态，无法审核；该记录只存在于本地，可由创建者执行 "
                       "dv instance delete " +
                       ToStd(instance.instance_code) + " 清理");
    return cli_support::kInvalidStateErrorCode;
  }
  if (instance.instance_status != bridge::kInstanceStatusPending) {
    output::PrintError("实例 \"" + ToStd(instance.instance_name) + "\" 状态为 \"" +
                       ToStd(bridge::InstanceStatusText(instance)) + "\"，无法审核");
    return cli_support::kInvalidStateErrorCode;
  }
  if (!EnsureDomainAuditable(domain, "审核实例化申请")) {
    return cli_support::kInvalidStateErrorCode;
  }

  const bridge::OpResult result =
      runtime.bridge.AuditInstanceRequest(instance.instance_code, approved);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  std::cout << std::endl;
  output::PrintSuccess("实例 \"" + ToStd(instance.instance_name) + "\" 已" +
                       (approved ? "授权" : "拒绝") + "。");
  return 0;
}

void AuditInstanceCommand::PrintHelp() const {
  std::cout << "审核实例化申请 (dv audit instance)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit instance <实例编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve/reject (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit instance INS_xxx --action approve" << std::endl;
  std::cout << "  dv audit instance INS_xxx --action reject" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeInstanceCommand() {
  return std::make_unique<AuditInstanceCommand>();
}

}  // namespace audit_commands
