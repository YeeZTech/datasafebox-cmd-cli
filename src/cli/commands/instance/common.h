#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <vector>

#include <core/byte.h>
#include <crypto/stdeth.h>
#include <toolkit/terminus.h>

#include "cli/auth_commands.h"
#include "cli/command_support.h"
#include "cli/instance_commands.h"
#include "cli/instance_whitelist_utils.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "kernel/trammel_client.h"
#include "net/api_client.h"
#include "net/sentry_client.h"
#include "services/audit_file_items.h"
#include "services/auto_submit_service.h"
#include "services/backend_labels.h"
#include "services/domain_key_service.h"
#include "services/instance_extra.h"
#include "services/instance_sync.h"
#include "storage/disk_provisioner.h"
#include "storage/luks_volume.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

// Helpers shared by the instance command implementations. Internal to this command group.
namespace instance_commands {

inline const char* k_forwarded_skey_key = "forwarded_skey";

std::string NormalizeWhitelistPathForMatch(const std::string& path);
const Audit* FindLatestMatchingWhitelistAudit(const std::vector<Audit>& audits,
                                              const api_client::Client::ApplyFile& acl_file);
struct EffectiveWhitelistAclResult {
  std::vector<api_client::Client::ApplyFile> files;
  bool pruned_rejected = false;
};
EffectiveWhitelistAclResult BuildEffectiveWhitelistAcl(
    const std::vector<api_client::Client::ApplyFile>& acl_files, const std::vector<Audit>& audits);
struct RemoveWhitelistBackendTarget {
  bool ok = false;
  std::string apply_code;
  std::string file_code;
  std::string error;
};
RemoveWhitelistBackendTarget ResolveRemoveWhitelistBackendTarget(
    Database& db, const DomainInstance& instance,
    const api_client::Client::ApplyFile& removed_file);
void UpdateWhitelistFromAcl(DomainInstance& instance,
                            const std::vector<api_client::Client::ApplyFile>& files);
bool IsPathWithinInstanceRoot(const std::string& instance_root_real_path,
                              const std::string& file_real_path);
struct ExportPathOwnershipCheckResult {
  bool ok = false;
  std::string instance_root_real_path;
  std::vector<std::string> invalid_paths;
  std::string error;
};
ExportPathOwnershipCheckResult CollectPathsOutsideInstanceRoot(
    const std::string& instance_root_path, const std::vector<std::string>& file_paths);
std::unique_ptr<DomainInstance> ResolveInstance(Database& db, const std::string& identifier,
                                                int& rc);

}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_INSTANCE_COMMON_H_
