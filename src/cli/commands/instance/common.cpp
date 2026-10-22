#include "cli/commands/instance/common.h"

#include "cli/sdk_facade.h"
#include "utils/expire_date.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace instance_commands {

using cli_support::ToQ;
using cli_support::ToStd;

std::string InstanceCodeFromPathShape(const std::string& canonical_path) {
  const std::string prefix(kInstanceMountRoot);
  if (canonical_path.rfind(prefix, 0) != 0) {
    return std::string();
  }
  const std::string rest = canonical_path.substr(prefix.size());
  const size_t slash = rest.find('/');
  return slash == std::string::npos ? rest : rest.substr(0, slash);
}

std::string InstanceStatusDisplayText(const dscc::InstanceInfo& info) {
  std::string text = ToStd(bridge::InstanceStatusText(info));
  // mounted 与 locality 都由守护进程算好随 InstanceInfo 下发。两者正交：mounted 说
  // "挂上了没有"，locality 说"能不能挂"。同样是"运行中但没挂载"，盘不在本机和盘
  // 在本机只是没恢复挂载，用户要做的事完全不同，不能糊成同一句话。
  const bool directory = info.storage_mode == dscc::InstanceStorageMode::kDirectory;
  const bool active = directory ? (info.directory_available && info.access_active) : info.mounted;
  if (info.instance_status != bridge::kInstanceStatusRunning || active) {
    return text;
  }
  switch (info.locality) {
    case bridge::kInstanceLocalityNotOnThisMachine:
      text += "（其他设备）";
      break;
    case bridge::kInstanceLocalityDeviceMissing:
      text += directory ? "（目录/原挂载不可用）" : "（磁盘未连接）";
      break;
    default:
      text += directory ? "（访问控制未恢复）" : "（未挂载）";
      break;
  }
  return text;
}

std::optional<dscc::InstanceInfo> ResolveInstance(const cli_support::CommandRuntime& runtime,
                                                  const std::string& identifier, int& rc) {
  rc = 0;
  const QString id = ToQ(identifier).trimmed();
  if (id.isEmpty()) {
    output::PrintError("请提供实例编号");
    rc = cli_support::kUnknownActionErrorCode;
    return std::nullopt;
  }

  // 直接按实例编号查询本地缓存。
  std::optional<dscc::InstanceInfo> direct = runtime.bridge.DetailInstance(id);
  if (direct.has_value()) {
    return direct;
  }

  // 退化为遍历可见安全域，仅按实例编号匹配（名称可能重复，不再作为查找依据）。
  const QList<dscc::DomainInfo> domains = runtime.bridge.ListDomains();
  for (const dscc::DomainInfo& domain : domains) {
    const QList<dscc::InstanceInfo> instances = runtime.bridge.ListInstances(domain.domain_code);
    for (const dscc::InstanceInfo& instance : instances) {
      if (instance.instance_code == id) {
        std::optional<dscc::InstanceInfo> detail =
            runtime.bridge.DetailInstance(instance.instance_code);
        return detail.has_value() ? detail : std::optional<dscc::InstanceInfo>(instance);
      }
    }
  }

  output::PrintError("未找到安全域实例: " + identifier);
  rc = cli_support::kNotFoundErrorCode;
  return std::nullopt;
}

bool EnsureInstanceCreator(const cli_support::CommandRuntime& runtime,
                           const dscc::InstanceInfo& info, const std::string& action_text) {
  if (info.creator_user_id.trimmed() != runtime.session.user_id.trimmed()) {
    output::PrintError("只有实例创建者才能" + action_text);
    return false;
  }
  return true;
}

bool EnsureInstanceRunning(const dscc::InstanceInfo& info, const std::string& action_text) {
  // 创建失败的实例状态码停在 0，"不在运行状态"这句没错但没说清楚问题在哪——它
  // 不是在等审核，而是压根没建成。措辞与 EnsureDomainWritable 对齐。
  if (bridge::IsInstanceCreateFailed(info)) {
    output::PrintError("安全域实例 \"" + ToStd(info.instance_name) + "\" 处于创建失败状态，无法" +
                       action_text);
    return false;
  }
  if (info.instance_status != bridge::kInstanceStatusRunning) {
    output::PrintError("实例 \"" + ToStd(info.instance_name) + "\" 不在运行状态，无法" +
                       action_text);
    return false;
  }
  if (info.storage_mode == dscc::InstanceStorageMode::kDirectory &&
      (!info.directory_available || !info.access_active)) {
    output::PrintError("目录实例的本机访问控制未启用，无法" + action_text +
                       "；请恢复原目录/挂载并执行 dv instance start " + ToStd(info.instance_code));
    return false;
  }
  return true;
}

bool EnsureInstanceLocallyAvailable(const dscc::InstanceInfo& info,
                                    const std::string& action_text) {
  if (bridge::IsInstanceLocallyAvailable(info)) {
    return true;
  }
  // 守护进程侧同样会挡（dv 与 dvwebd 走的是同一批 RPC），这里只是把话说在前面，
  // 免得用户走完一整段确认交互才被拒。
  output::PrintError("无法" + action_text + "：" + ToStd(bridge::InstanceLocalityReasonText(info)));
  return false;
}

bool EnsureNoCreateFailedConflict(const cli_support::CommandRuntime& runtime,
                                  const QString& domain_code, const std::string& instance_name,
                                  const std::string& disk_partition, int* rc) {
  *rc = 0;
  const auto conflict = bridge::FindCreateFailedConflict(runtime.bridge.ListInstances(domain_code),
                                                         ToQ(instance_name), ToQ(disk_partition));
  if (!conflict.has_value()) {
    return true;
  }
  const std::string code = ToStd(conflict->instance_code);
  if (conflict->instance_name.trimmed() == ToQ(instance_name).trimmed()) {
    output::PrintError("该安全域下已有同名且创建失败的实例 " + code +
                       "，请先执行 dv instance delete " + code + " 清理后再创建");
    // 6 = 重名，同 dv domain create。
    *rc = 6;
    return false;
  }
  output::PrintError("磁盘分区 " + disk_partition + " 上已有创建失败的实例 " + code +
                     "，请先执行 dv instance delete " + code + " 清理后再创建");
  *rc = cli_support::kInvalidStateErrorCode;
  return false;
}

std::string FormatExpireAt(uint64_t expire_at_ms) {
  // 只展示后端给出的到期时刻本身，不在本地判定"是否已过期"：本机时间可被
  // 管理员任意修改，是否到期一律由内核按单调时钟裁决。
  //
  // 走 utils::FormatExpireDate 而不是 bridge::FormatTimestamp：后者按本机时区渲染，
  // 而授权日期是以 UTC+8 填写并存储的，两边不一致会让用户看到一个与自己填的日期
  // 对不上的截止时刻。createTime 那类时间戳不受影响，仍用 FormatTimestamp。
  return utils::FormatExpireDate(static_cast<int64_t>(expire_at_ms));
}

}  // namespace instance_commands
