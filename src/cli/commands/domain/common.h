#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_COMMON_H_

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#include "cli/auth_commands.h"
#include "cli/command_support.h"
#include "cli/domain_commands.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

// Helpers shared by the domain command implementations. Internal to this command group.
namespace domain_commands {

uintmax_t SafeFileSize(const std::string& path);
void PrintEncryptProgressLine(int percent);
int CalculateEncryptPercent(uintmax_t output_bytes, uintmax_t input_bytes);
void NormalizeVisibleUsers(std::vector<VisibleUser>* visible_users, const std::string& domain_code);
bool HasVisibleUserAuthUserId(const std::vector<VisibleUser>& visible_users,
                              const std::string& auth_user_id);
void EnsureSyntheticVisibleUser(Domain* domain, const std::string& current_user);
void MergeDomainDetailFromBackend(Domain* domain,
                                  const api_client::Client::DomainDetailResult& detail_result,
                                  const std::string& current_user);
DomainInstance MergeDomainInstanceFromBackend(
    const DomainInstance* local_instance,
    const api_client::Client::InstanceListItem& remote_instance,
    const std::string& fallback_domain_code);
void PersistMergedDomainInstance(Database& db, const DomainInstance& instance);
void DeleteStaleLocalDomainInstance(Database& db, const Domain& detail,
                                    const DomainInstance& local_instance);
void MergeDomainInstancesFromBackend(
    Database& db, Domain* detail,
    const std::vector<api_client::Client::InstanceListItem>& remote_instances);
bool ResolveVisibleUserInput(Database& db, api_client::Client& api, const std::string& token,
                             const std::string& input, VisibleUser& visible_user,
                             std::string& error);
bool EnsureDomainWritable(const Domain& detail, const std::string& action_text);
std::string ApplyStatusFromBackend(int is_approved);
std::string DisplayApplicant(Database& db, const std::string& auth_user_id);
std::string DisplayAuditApplicant(Database& db, const Audit& audit);
std::string DisplayAuditFileName(const FileItem& item);
std::string ResolveInstanceName(Database& db, const std::map<std::string, std::string>& instances,
                                const std::string& instance_code);
struct DomainWhitelistRow {
  std::string apply_code;
  std::string applicant;
  std::string app_name;
  std::string status;
  std::string apply_time;
  std::string instance_name;
};
struct DomainExportRow {
  std::string apply_code;
  std::string applicant;
  std::string file_name;
  std::string file_size;
  std::string status;
  std::string apply_time;
  std::string instance_name;
};
std::string AggregateGroupedApplyStatus(const std::vector<int>& is_approved_values);
std::vector<DomainWhitelistRow> BuildWhitelistRowsFromBackend(
    Database& db, const std::vector<api_client::Client::InstanceApplyListItem>& items);
std::vector<DomainExportRow> BuildExportRowsFromBackend(
    Database& db, const std::vector<api_client::Client::InstanceApplyListItem>& items);
std::vector<DomainWhitelistRow> BuildWhitelistRowsFromLocal(
    Database& db, const Domain& detail, const std::map<std::string, std::string>& instances);
std::vector<DomainExportRow> BuildExportRowsFromLocal(
    Database& db, const Domain& detail, const std::map<std::string, std::string>& instances);

}  // namespace domain_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_COMMON_H_
