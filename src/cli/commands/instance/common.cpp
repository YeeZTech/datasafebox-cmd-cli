#include "cli/commands/instance/common.h"

#include "bridge/dscc_bridge.h"
#include "utils/table_printer.h"

namespace instance_commands {

using cli_support::ToQ;
using cli_support::ToStd;

std::optional<dscc::InstanceInfo> ResolveInstance(const cli_support::CommandRuntime& runtime,
                                                  const std::string& identifier, int& rc) {
  rc = 0;
  const QString id = ToQ(identifier).trimmed();
  if (id.isEmpty()) {
    output::PrintError("请提供实例名称或编号");
    rc = cli_support::kUnknownActionErrorCode;
    return std::nullopt;
  }

  // 直接按实例编号查询本地缓存。
  std::optional<dscc::InstanceInfo> direct = runtime.bridge.DetailInstance(id);
  if (direct.has_value()) {
    return direct;
  }

  // 退化为遍历可见安全域，按编号或名称匹配。
  const QList<dscc::DomainInfo> domains = runtime.bridge.ListDomains();
  for (const dscc::DomainInfo& domain : domains) {
    const QList<dscc::InstanceInfo> instances = runtime.bridge.ListInstances(domain.domain_code);
    for (const dscc::InstanceInfo& instance : instances) {
      if (instance.instance_code == id || instance.instance_name == id) {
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
  if (info.instance_status != bridge::kInstanceStatusRunning) {
    output::PrintError("实例 \"" + ToStd(info.instance_name) + "\" 不在运行状态，无法" +
                       action_text);
    return false;
  }
  return true;
}

}  // namespace instance_commands
