#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_

#include <optional>
#include <string>

#include "cli/command_support.h"

// Helpers shared by the instance command implementations. Internal to this command group.
namespace instance_commands {

// 按 实例编号 查找当前用户的安全域实例（遍历可见安全域）。
// 名称可能重复，不再作为查找依据；失败时打印错误并设置 rc。
std::optional<dscc::InstanceInfo> ResolveInstance(const cli_support::CommandRuntime& runtime,
                                                  const std::string& identifier, int& rc);

// 仅实例创建者可执行的操作校验；不满足时打印错误。
bool EnsureInstanceCreator(const cli_support::CommandRuntime& runtime,
                           const dscc::InstanceInfo& info, const std::string& action_text);

// 实例必须处于“运行中”才能执行的操作校验；不满足时打印错误。
bool EnsureInstanceRunning(const dscc::InstanceInfo& info, const std::string& action_text);

}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_
