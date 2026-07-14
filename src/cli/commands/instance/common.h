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

// ---- 挂载探测（读 /proc/self/mountinfo，本进程内完成，无需守护进程）----

struct MountEntry {
  std::string mount_point;
  std::string source;
};

// 规范化路径但不要求路径存在：对最深的已存在祖先做 realpath（解符号链接）
// 后再拼回不存在的尾段。
std::string CanonicalizePath(const std::string& raw);

// 返回覆盖该路径的最长挂载点（按路径分量前缀匹配）。
std::optional<MountEntry> FindCoveringMount(const std::string& canonical_path);

// 实例分区是否真实挂载：/mnt/<实例编号> 是挂载根、且来源是对应的
// /dev/mapper/dv-<实例编号> 映射。状态"运行中"但此处为 false 即机器重启后
// 的割裂状态（挂载与内核域丢失），可由 dv instance start 恢复。
bool IsInstanceMounted(const std::string& instance_code);

// 实例状态展示文本；运行中但未挂载时标注"（未挂载）"。
std::string InstanceStatusDisplayText(const dscc::InstanceInfo& info);

}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_
