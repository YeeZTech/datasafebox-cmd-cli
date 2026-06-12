#ifndef DATASAFEBOX_CMD_CLI_SRC_SERVICES_INSTANCE_SYNC_H_
#define DATASAFEBOX_CMD_CLI_SRC_SERVICES_INSTANCE_SYNC_H_

#include <string>
#include <vector>

#include "db/database.h"
#include "net/api_client.h"

// Synchronization of the local instance/audit cache with backend state. Backend reads that fail
// degrade to the local cache with a printed warning; cache writes that fail never abort the
// calling flow.
namespace services {

// Refreshes one apply audit's status and file items from /api/instanceApply/files.
void RefreshApplyAuditFromBackend(Database& db, api_client::Client& api, const std::string& token,
                                  Audit& audit, const std::string& apply_label);

// Merges remote apply-file listings with locally cached items for display.
void BuildSyncedApplyFileItemsForInstanceShow(
    const Audit* existing_audit, const DomainInstance& instance, int apply_type,
    const std::vector<api_client::Client::InstanceApplyFileListItem>& remote_files,
    std::vector<FileItem>& file_items, long long& total_file_size);

// Pulls all applies of one type for the instance and persists them locally.
bool SyncInstanceApplyAuditsForShow(Database& db, api_client::Client& api, const std::string& token,
                                    const DomainInstance& instance, int apply_type,
                                    const std::string& apply_label);

bool IsInstanceMissingOnBackend(const api_client::Client::InstanceDetailResult& detail_result);
void DeleteStaleLocalInstance(Database& db, const DomainInstance& instance);
void ApplyInstanceDetailToLocalInstance(
    const api_client::Client::InstanceDetailResult& detail_result, DomainInstance& instance);

// Refreshes one instance for the list view; sets removed=true if it vanished on the backend.
bool RefreshLocalInstanceForList(Database& db, api_client::Client& api, const std::string& token,
                                 DomainInstance& instance, bool& removed);

// The instance status the delete flow should act on, refreshed from the backend when possible.
std::string ResolveDeleteEffectiveStatus(Database& db, api_client::Client& api,
                                         const std::string& token, DomainInstance& instance);

}  // namespace services

#endif  // DATASAFEBOX_CMD_CLI_SRC_SERVICES_INSTANCE_SYNC_H_
