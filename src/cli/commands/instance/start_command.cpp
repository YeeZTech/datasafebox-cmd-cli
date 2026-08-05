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

using cli_support::ToStd;

class StartCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "start"; }
  const char* Summary() const override { return "启动安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int StartCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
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
  if (!EnsureInstanceCreator(runtime, *instance, "启动实例")) {
    return cli_support::kPermissionErrorCode;
  }
  // 启动要解锁并挂载这块加密盘，盘不在本机就无从谈起。先于下面的"恢复确认"判：
  // 那个分支原本会让用户确认一遍，再撞上一句含义不明的"不是块设备"。
  // 创建失败的记录留给下面按状态分支给出更贴切的提示。
  if (!bridge::IsInstanceCreateFailed(*instance) &&
      !EnsureInstanceLocallyAvailable(*instance, "启动实例")) {
    return cli_support::kInvalidStateErrorCode;
  }

  if (instance->instance_status == bridge::kInstanceStatusRunning) {
    if (instance->mounted) {
      output::PrintInfo("实例已经在运行中。");
      std::cout << "挂载点: " << ToStd(instance->mount_point) << std::endl;
      return 0;
    }
    // 运行中但挂载丢失（机器重启后）：start 幂等地恢复实机状态（重挂载 +
    // 重注册内核域），不会重复计费/上报运行。
    std::cout << std::endl;
    output::PrintDetailBox("恢复确认", {{"实例名称", ToStd(instance->instance_name)},
                                        {"路径", ToStd(instance->disk_partition)},
                                        {"当前状态", "运行中（未挂载）"}});
    if (!options.force &&
        !output::Confirm("实例状态为运行中，但挂载未恢复（可能因机器重启），确认恢复挂载？")) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
    std::cout << "正在恢复安全域实例挂载（解锁并挂载加密盘）..." << std::endl;
    const bridge::OpResult result = runtime.bridge.StartInstance(instance->instance_code);
    if (!result.ok) {
      output::PrintError(ToStd(result.error));
      return cli_support::kGeneralErrorCode;
    }
    output::PrintSuccess("安全域实例 \"" + ToStd(instance->instance_name) + "\" 挂载已恢复！");
    std::cout << "挂载点: " << ToStd(instance->mount_point) << std::endl;
    return 0;
  }
  if (instance->instance_status != bridge::kInstanceStatusApproved) {
    // 创建失败的状态码也是 0，但它等不到审核——后端没有这条申请。必须先判，否则
    // 用户会照着"请等待安全域创建者审核"一直等下去。
    if (bridge::IsInstanceCreateFailed(*instance)) {
      output::PrintError("安全域实例 \"" + ToStd(instance->instance_name) +
                         "\" 处于创建失败状态，无法启动；可执行 dv instance delete " +
                         ToStd(instance->instance_code) + " 清理该记录后重新创建");
    } else if (instance->instance_status == bridge::kInstanceStatusPending) {
      output::PrintError("实例尚未审核通过，请等待安全域创建者审核");
    } else {
      output::PrintError("实例当前状态为 \"" + ToStd(bridge::InstanceStatusText(*instance)) +
                         "\"，无法启动");
    }
    return cli_support::kInvalidStateErrorCode;
  }

  std::cout << std::endl;
  output::PrintDetailBox("启动确认", {{"实例名称", ToStd(instance->instance_name)},
                                      {"路径", ToStd(instance->disk_partition)},
                                      {"当前状态", "已授权"}});
  if (!options.force && !output::Confirm("确认启动实例？")) {
    output::PrintInfo("操作已取消。");
    return 0;
  }

  std::cout << "正在启动安全域实例（解锁并挂载加密盘）..." << std::endl;
  const bridge::OpResult result = runtime.bridge.StartInstance(instance->instance_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("安全域实例 \"" + ToStd(instance->instance_name) + "\" 已启动！");
  std::cout << "挂载点: /mnt/" << ToStd(instance->instance_code) << std::endl;
  return 0;
}

void StartCommand::PrintHelp() const {
  std::cout << "启动安全域实例 (dv instance start)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance start <实例编号> [--force]" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 启动时会获取 encryptedDomainPriKey 并在内存中解密为安全域私钥，"
               "用于解锁实例 LUKS 加密盘并挂载到 /mnt/<实例编号>。"
            << std::endl;
  std::cout << "注意: 只有状态为\"已授权\"的实例才能启动。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeStartCommand() {
  return std::make_unique<StartCommand>();
}

}  // namespace instance_commands
