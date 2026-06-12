#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_COMMON_H_

#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

#include <core/byte.h>

#include "cli/audit_commands.h"
#include "cli/auth_commands.h"
#include "cli/command_support.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "services/domain_key_service.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

// Helpers shared by the audit command implementations. Internal to this command group.
namespace audit_commands {

std::string BuildAuditFilePath(const DomainInstance& instance, const std::string& file_name);
std::string ApplyAuditLabel(int apply_type);
std::string ApplyAuditReasonLabel(int apply_type);
std::string ApplyAuditFilesTitle(int apply_type);
std::string ApplyAuditReadOnlyAction(int apply_type);
void MergeCreatorDomainCacheFromListItem(Domain* domain,
                                         const api_client::Client::DomainListItem& remote,
                                         const std::string& current_user);
DomainInstance MergeAuditInstanceFromBackend(
    const DomainInstance* local_instance,
    const api_client::Client::InstanceListItem& remote_instance,
    const std::string& fallback_domain_code);
bool EnsureAuditDomainCache(Database& db, const std::string& domain_code,
                            const std::string& domain_name, const std::string& current_user,
                            const std::string& status, const std::string& public_key,
                            const std::string& private_key, std::string& warning);
void WarmCreatorDomainsAndInstancesForAuditList(
    Database& db, api_client::Client& api, const std::string& token,
    const std::string& current_user, std::map<std::string, DomainInstance>& instance_cache);
bool PersistAuditInstanceCache(Database& db, DomainInstance& instance,
                               const std::string& current_user, const std::string& fallback_name,
                               const std::string& fallback_creator,
                               const std::string& fallback_domain_name, std::string& warning);
bool NeedsAuditApplyInstanceDisplayHydration(const DomainInstance& instance);
bool EnsureDomainNotClosedForAudit(const Domain& detail, const std::string& action_text);
std::string FormatApplyFileItem(const FileItem& item);
std::string DisplayFileName(const FileItem& item);
const FileItem* FindFileItemByCode(const std::vector<FileItem>& items,
                                   const std::string& file_code);
FileItem* FindFileItemByCode(std::vector<FileItem>& items, const std::string& file_code);
void BuildSyncedApplyFileItems(
    const Audit* existing_request, const DomainInstance& instance, int apply_type,
    const std::vector<api_client::Client::InstanceApplyFileListItem>& remote_files,
    std::vector<FileItem>& file_items, long long& total_file_size, std::string& reject_reason);
void BuildAuditFileItemsFromListAudit(
    const Audit* existing_request, const DomainInstance& instance, int apply_type,
    const std::vector<api_client::Client::InstanceApplyAuditListItem>& remote_items,
    std::vector<FileItem>& file_items, long long& total_file_size);
bool NeedsInstanceHydration(const DomainInstance& instance, bool require_volume_size);
bool HydrateInstanceFromBackendIfNeeded(Database& db, api_client::Client& api,
                                        const std::string& token, DomainInstance& instance,
                                        bool require_volume_size, const std::string& current_user,
                                        std::string& error);
bool NeedsApplyAuditFileHydration(const Audit& audit, const std::string& file_code,
                                  bool require_hash);
bool HydrateApplyAuditFilesFromBackendIfNeeded(Database& db, api_client::Client& api,
                                               const std::string& token, Audit& audit,
                                               const DomainInstance& instance,
                                               const std::string& file_code, bool require_hash,
                                               std::string& error);
struct ApplyAuditContext {
  std::unique_ptr<Audit> request;
  std::unique_ptr<DomainInstance> instance;
  std::unique_ptr<Domain> domain_detail;
  std::string current_user;
};
int LoadApplyAuditContext(Database& db, const std::string& apply_code, int expected_apply_type,
                          const std::string& permission_action, ApplyAuditContext& ctx);
int ShowApplyDetailCommon(const CommandOptions& options, int expected_apply_type);
int AuditApplyCommon(const CommandOptions& options, int expected_apply_type);
bool SyncPendingInstancesFromAuditApi(Database& db, api_client::Client& api,
                                      const std::string& token, const std::string& current_user,
                                      std::map<std::string, DomainInstance>& instance_cache,
                                      std::string& error);
bool SyncPendingApplyAuditsFromAuditApi(Database& db, api_client::Client& api,
                                        const std::string& token, int apply_type,
                                        const std::string& apply_label,
                                        const std::string& current_user,
                                        std::map<std::string, DomainInstance>& instance_cache,
                                        std::set<std::string>& detail_attempted_instance_codes,
                                        std::set<std::string>& warned_instance_codes,
                                        std::string& error);
bool ResolveDomainCreatorAuthUserId(const Domain& domain, std::string& auth_user_id,
                                    std::string& error);

}  // namespace audit_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_AUDIT_COMMON_H_
