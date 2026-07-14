#include "cli/commands/audit/common.h"

#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace audit_commands {

using cli_support::ToQ;
using cli_support::ToStd;

QList<dscc::DomainInfo> CreatorDomains(const cli_support::CommandRuntime& runtime,
                                       bridge::OpResult* status) {
  QList<dscc::DomainInfo> result;
  const QList<dscc::DomainInfo> domains = runtime.bridge.ListDomains(status);
  for (const dscc::DomainInfo& domain : domains) {
    if (bridge::IsDomainCreateFailed(domain)) {
      continue;
    }
    if (domain.creator_user_id.trimmed() == runtime.session.user_id.trimmed()) {
      result.append(domain);
    }
  }
  return result;
}

std::optional<std::pair<dscc::InstanceInfo, dscc::DomainInfo>> FindInstanceByCode(
    const cli_support::CommandRuntime& runtime, const std::string& instance_code) {
  const QString needle = ToQ(instance_code).trimmed();
  if (needle.isEmpty()) {
    return std::nullopt;
  }
  const QList<dscc::DomainInfo> domains = CreatorDomains(runtime);
  for (const dscc::DomainInfo& domain : domains) {
    const QList<dscc::InstanceInfo> instances = runtime.bridge.ListInstances(domain.domain_code);
    for (const dscc::InstanceInfo& instance : instances) {
      if (instance.instance_code == needle) {
        return std::make_pair(instance, domain);
      }
    }
  }
  return std::nullopt;
}

std::vector<AuditMatch> FindAuditsByApplyCode(const cli_support::CommandRuntime& runtime,
                                              const std::string& apply_code, uint32_t apply_type) {
  std::vector<AuditMatch> matches;
  const QString needle = ToQ(apply_code).trimmed();
  if (needle.isEmpty()) {
    return matches;
  }
  const QList<dscc::DomainInfo> domains = CreatorDomains(runtime);
  for (const dscc::DomainInfo& domain : domains) {
    const QList<dscc::AuditInfo> audits = runtime.bridge.ListAudits(domain.domain_code, apply_type);
    for (const dscc::AuditInfo& audit : audits) {
      if (audit.apply_code == needle) {
        matches.push_back(AuditMatch{audit, domain});
      }
    }
  }
  return matches;
}

bool EnsureDomainAuditable(const dscc::DomainInfo& domain, const std::string& action_text) {
  if (!bridge::IsDomainInactive(domain)) {
    return true;
  }
  output::PrintError("安全域 \"" + ToStd(domain.domain_name) + "\" 处于" +
                     ToStd(bridge::DomainStatusText(domain)) + "状态，无法" + action_text);
  return false;
}

bool ParseAuditAction(const std::string& action, bool* approved) {
  if (action.empty()) {
    output::PrintError("请提供审核操作 (--action): approve 或 reject");
    return false;
  }
  if (action != "approve" && action != "reject") {
    output::PrintError("审核操作必须是 'approve' 或 'reject'");
    return false;
  }
  if (approved) {
    *approved = (action == "approve");
  }
  return true;
}

std::string ResolveInstanceName(const cli_support::CommandRuntime& runtime,
                                const QString& domain_code, const QString& instance_code) {
  if (instance_code.trimmed().isEmpty()) {
    return "-";
  }
  const QList<dscc::InstanceInfo> instances = runtime.bridge.ListInstances(domain_code);
  for (const dscc::InstanceInfo& instance : instances) {
    if (instance.instance_code == instance_code && !instance.instance_name.isEmpty()) {
      return ToStd(instance.instance_name);
    }
  }
  return ToStd(instance_code);
}

}  // namespace audit_commands
