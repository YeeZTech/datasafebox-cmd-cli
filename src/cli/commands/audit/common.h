#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_COMMON_H_

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cli/command_support.h"

// Helpers shared by the audit command implementations. Internal to this command group.
namespace audit_commands {

// 我创建的安全域（审核权限的范围），过滤创建失败的占位记录。
// status（可选）带出底层查询错误，供调用方与"确实为空"区分。
QList<dscc::DomainInfo> CreatorDomains(const cli_support::CommandRuntime& runtime,
                                       bridge::OpResult* status = nullptr);

// 在我创建的安全域中按实例编号查找实例。
std::optional<std::pair<dscc::InstanceInfo, dscc::DomainInfo>> FindInstanceByCode(
    const cli_support::CommandRuntime& runtime, const std::string& instance_code);

struct AuditMatch {
  dscc::AuditInfo audit;
  dscc::DomainInfo domain;
};

// 在我创建的安全域中按申请编号查找审核记录（一条申请可能对应多条文件记录）。
std::vector<AuditMatch> FindAuditsByApplyCode(const cli_support::CommandRuntime& runtime,
                                              const std::string& apply_code, uint32_t apply_type);

// 审核操作前校验安全域未关闭；不满足时打印错误。
bool EnsureDomainAuditable(const dscc::DomainInfo& domain, const std::string& action_text);

// 解析 --action 选项；非法时打印错误并返回 false。
bool ParseAuditAction(const std::string& action, bool* approved);

// 按域内实例列表解析实例名称。
std::string ResolveInstanceName(const cli_support::CommandRuntime& runtime,
                                const QString& domain_code, const QString& instance_code);

}  // namespace audit_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_COMMON_H_
