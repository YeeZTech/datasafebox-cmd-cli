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

class DeleteInstanceCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "delete"; }
  const char* Summary() const override { return "删除安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int DeleteInstanceCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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
  if (!EnsureInstanceCreator(runtime, *instance, "删除实例")) {
    return cli_support::kPermissionErrorCode;
  }

  const bool running = instance->instance_status == bridge::kInstanceStatusRunning;
  // 运行中的实例，删除必然要格式化那块加密盘。盘不在本机就只会先把后端记录删掉，
  // 让另一台机器上的数据变成谁也管不到的孤儿——必须挡在确认交互之前。
  // 未运行的实例磁盘从未被动过（LUKS 初始化发生在首次启动），照常放行。
  const bool directory = instance->storage_mode == dscc::InstanceStorageMode::kDirectory;
  const bool release_directory = directory && !instance->directory_path.isEmpty() &&
                                 instance->disk_partition.isEmpty() &&
                                 instance->volumn_id.isEmpty();
  if (!release_directory && running && !bridge::IsInstanceCreateFailed(*instance) &&
      !EnsureInstanceLocallyAvailable(*instance, "删除实例")) {
    return cli_support::kInvalidStateErrorCode;
  }
  if (!options.force) {
    std::cout << std::endl;
    if (directory) {
      output::PrintWarning(
          "删除目录实例仅释放本机访问控制与绑定，不删除、卸载或格式化原目录/数据。");
    } else if (running) {
      output::PrintWarning("删除运行中的实例会卸载并格式化对应磁盘分区，所有数据将无法恢复。");
    }
    if (!output::Confirm("确认删除实例 \"" + ToStd(instance->instance_name) + "\"？")) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  const bridge::OpResult result = runtime.bridge.DeleteInstance(instance->instance_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("安全域实例 \"" + ToStd(instance->instance_name) + "\" 已删除。");
  return 0;
}

void DeleteInstanceCommand::PrintHelp() const {
  std::cout << "删除安全域实例 (dv instance delete)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance delete <实例编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --force  跳过确认提示" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 磁盘模式删除运行中的实例会卸载并格式化加密盘，数据不可恢复。" << std::endl;
  std::cout << "      目录模式仅释放本机访问控制和绑定，原目录及数据保留。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeDeleteInstanceCommand() {
  return std::make_unique<DeleteInstanceCommand>();
}

}  // namespace instance_commands
