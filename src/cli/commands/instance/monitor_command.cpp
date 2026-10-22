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

class MonitorCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "monitor"; }
  const char* Summary() const override { return "实时监控实例运行态"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int MonitorCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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

  std::cout << std::endl;
  std::cout << "正在监控实例 " << ToStd(instance->instance_name) << " 的运行态 (Ctrl-C 退出)..."
            << std::endl;

  QString error;
  const bool ok = runtime.bridge.StreamInstanceStatus(
      instance->instance_code,
      [](const bridge::InstanceStatusInfo& s) -> bool {
        // 心跳帧带的是同一份状态，逐条打出来会把屏幕刷满 2s 一行的重复内容。
        if (s.heartbeat) {
          return true;
        }
        const char* state = s.state == 1 ? "运行中" : "已停止";
        std::cout << "[" << ToStd(bridge::FormatTimestamp(s.last_event_ts / 1000000ULL)) << "] "
                  << "状态=" << state << " 域ID=" << s.domain_id
                  << " 实例根=" << ToStd(s.mount_point) << std::endl;
        return true;  // keep streaming until the process is interrupted
      },
      &error);

  if (!ok) {
    output::PrintError("实例状态流中断: " + ToStd(error));
    return cli_support::kGeneralErrorCode;
  }
  return 0;
}

void MonitorCommand::PrintHelp() const {
  std::cout << "实时监控实例运行态 (dv instance monitor)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance monitor <实例编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 订阅守护进程的实例运行态流，实时打印状态与最近一次内核事件时间。"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeMonitorCommand() {
  return std::make_unique<MonitorCommand>();
}

}  // namespace instance_commands
