#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_

#include <cstdint>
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

// 实例的数据卷必须此刻就在本机才能执行的操作校验（启动/加白名单/删除）；
// 不满足时打印错误。同一账号在多台机器登录时，从别处同步来的实例在本机既没有
// 磁盘路径也没有卷，locality 由守护进程判定后随 InstanceInfo 下发。
bool EnsureInstanceLocallyAvailable(const dscc::InstanceInfo& info, const std::string& action_text);

// 创建前的去重：同一安全域下若已有**创建失败**的同名或同盘实例，打印错误、写回
// 退出码并返回 false。上一次创建失败留下的 TMP_I 记录只存在于本地，不拦就会随每
// 次重试越攒越多（同盘那条还会因为 volume id 被占用让重试在 CoreLib 里报一句看不
// 懂的英文）。判定本身在 bridge::FindCreateFailedConflict，与 web 网关共用。
//
// 同盘比对是字符串比对，而库里存的是 CoreLib 解析后的设备路径，所以换一种写法
// 指同一块盘（软链、by-uuid）时匹配不上。那只是漏报：真正的兜底仍是 CoreLib 的
// volume id 占用检查，这里做的是把最常见的"原样重试一次"变成一句能照做的提示。
bool EnsureNoCreateFailedConflict(const cli_support::CommandRuntime& runtime,
                                  const QString& domain_code, const std::string& instance_name,
                                  const std::string& disk_partition, int* rc);

// 实例挂载根。**这是 CoreLib 约定的镜像**，权威定义在
// dscc::storage::MountPointForInstance / LuksMapperPathForInstance。
//
// 瘦客户端不链接 CoreLib，拿不到那个函数；而 `dv instance resolve` 对"普通路径"
// 必须做到零开销——不登录、不连守护进程就能分类（典枢客户端每次普通下载都会
// 调它，见 test/cli_contract_smoke.cpp 的契约）。因此这里保留唯一一份镜像，
// 仅用于**快速排除**明显无关的路径；一旦形状匹配，真正的判定仍交给守护进程的
// ResolvePath（它走 CoreLib）。
//
// 改 CoreLib 的挂载布局时这里必须同步改，contract 测试负责让"只改了一边"失败。
inline constexpr const char* kInstanceMountRoot = "/mnt/";

// 路径形状上是否可能属于某个实例；返回候选实例编号，不匹配返回空串。
// 只看字符串，不查挂载表、不连守护进程。
std::string InstanceCodeFromPathShape(const std::string& canonical_path);

// 实例状态展示文本；运行中但未挂载时标注"（未挂载）"。
//
// 挂载探测已不在这里做：挂载点的命名（/mnt/<编号> ← /dev/mapper/dv-<编号>）是
// CoreLib 的约定，由它创建、也只该由它解释。守护进程用 dscc::storage 算好后随
// InstanceInfo 一起下发（mount_point / mounted 两个字段），瘦客户端直接读——
// 此前这里手写了一份 /proc/self/mountinfo 解析 + 字符串前缀反推，约定一变就
// 静默失配（把"运行中"的实例显示成"未挂载"）。
std::string InstanceStatusDisplayText(const dscc::InstanceInfo& info);

// ---- 授权期限展示 ----

// 到期时刻（epoch 毫秒，0 = 永久）的中文展示。只展示后端给的时刻本身，不在本地
// 判定"是否已过期"——本机时间可被任意修改，到期与否一律由内核按单调时钟裁决。
// 用户输入方向的日期解析见 utils::ParseExpireDateToMs。
std::string FormatExpireAt(uint64_t expire_at_ms);

}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_
