#include "instance_commands.h"
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <vector>

#include <core/byte.h>
#include <crypto/stdeth.h>
#include <fcntl.h>
#include <libcryptsetup.h>
#include <limits.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <toolkit/terminus.h>
#include <unistd.h>

#include "auth_commands.h"
#include "command_support.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "instance_whitelist_utils.h"
#include "net/api_client.h"
#include "net/sentry_client.h"
#include "trammel_dev.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace instance_commands {
void PrintCreateHelp();
void PrintListHelp();
void PrintShowHelp();
void PrintStartHelp();
void PrintDeleteHelp();
void PrintAddWhitelistHelp();
void PrintRemoveWhitelistHelp();
void PrintImportHelp();
void PrintExportHelp();
}  // namespace instance_commands

namespace {
const char* k_trammel_domain_id_key = "trammel_domain_id";
const char* k_forwarded_skey_key = "forwarded_skey";
using cli_support::AggregateWhitelistApplyState;
using cli_support::AggregateWhitelistApplyStatus;
using cli_support::ChooseApplicant;
using cli_support::InstanceStatusFromBackend;
using cli_support::IsNullLiteral;
using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using instance_commands::internal::ApplyAutoSubmitTarget;
using instance_commands::internal::AutoSubmitResultEntry;
using instance_commands::internal::AutoSubmitSummary;
using instance_commands::internal::InstanceMountState;

const cli_support::CommandAction kActions[] = {
    {"create", "创建安全域实例", instance_commands::Create, instance_commands::PrintCreateHelp},
    {"list", "查看实例列表", instance_commands::List, instance_commands::PrintListHelp},
    {"show", "查看实例详情", instance_commands::Show, instance_commands::PrintShowHelp},
    {"start", "启动安全域实例", instance_commands::Start, instance_commands::PrintStartHelp},
    {"delete", "删除安全域实例", instance_commands::DeleteInstance,
     instance_commands::PrintDeleteHelp},
    {"add-whitelist", "添加应用白名单", instance_commands::AddWhitelist,
     instance_commands::PrintAddWhitelistHelp},
    {"remove-whitelist", "移除应用白名单", instance_commands::RemoveWhitelist,
     instance_commands::PrintRemoveWhitelistHelp},
    {"import", "导入文件至实例", instance_commands::ImportFile, instance_commands::PrintImportHelp},
    {"export", "申请导出文件", instance_commands::ExportFile, instance_commands::PrintExportHelp},
};

int ParseTrammelDomainId(const std::string& extra);
bool VerifyApproveSignatureDirect(const std::string& approve_sig_hex,
                                  const std::string& file_hash_hex,
                                  const std::string& public_key_hex, std::string& error);
bool AddFileWhitelistByIoctl(const std::string& path, const std::string& hash_hex,
                             std::string& error);
bool AddProcWhitelistByIoctl(int domain_id, const std::string& path, const std::string& hash_hex,
                             std::string& error);
bool IsInstanceMissingOnBackend(const api_client::Client::InstanceDetailResult& detail_result);
void DeleteStaleLocalInstance(Database& db, const DomainInstance& instance);
void ApplyInstanceDetailToLocalInstance(
    const api_client::Client::InstanceDetailResult& detail_result, DomainInstance& instance);

void RefreshApplyAuditFromBackend(Database& db, api_client::Client& api, const std::string& token,
                                  Audit& audit, const std::string& apply_label) {
  if (audit.apply_code.empty()) {
    return;
  }

  auto files_result = api.ListInstanceApplyFiles(token, audit.apply_code, 1, -1);
  if (!files_result.ok) {
    output::PrintWarning("调用 /api/instanceApply/files 失败，使用本地" + apply_label +
                         "状态: " + audit.apply_code);
    return;
  }

  bool audit_changed = false;
  bool file_items_changed = false;

  if (audit.apply_type == 2) {
    if (export_audit_utils::MergeBackendFileStatuses(audit.file_items, files_result.items)) {
      file_items_changed = true;
    }
    std::string refreshed_status = export_audit_utils::AggregateApplyStatus(audit.file_items);
    if (refreshed_status != audit.status) {
      audit.status = refreshed_status;
      audit_changed = true;
    }
  } else {
    int aggregated_status = -1;
    for (const auto& item : files_result.items) {
      if (aggregated_status < 0) {
        aggregated_status = item.is_approved;
      } else if (aggregated_status == 0 || item.is_approved == 0) {
        aggregated_status = 0;
      } else if (aggregated_status == 2 || item.is_approved == 2) {
        aggregated_status = 2;
      } else {
        aggregated_status = 1;
      }

      if (item.file_code.empty()) {
        continue;
      }
      for (auto& file_item : audit.file_items) {
        if (file_item.file_code != item.file_code) {
          continue;
        }
        if (!item.approve_sign.empty() && !IsNullLiteral(item.approve_sign) &&
            file_item.approve_sig.empty()) {
          file_item.approve_sig = item.approve_sign;
          file_items_changed = true;
        }
        if (!item.file_path.empty() && file_item.file_path.empty()) {
          file_item.file_path = item.file_path;
          file_items_changed = true;
        }
        if (item.is_master >= 0 && file_item.is_master != item.is_master) {
          file_item.is_master = item.is_master;
          file_items_changed = true;
        }
        break;
      }
    }

    std::string refreshed_status;
    if (aggregated_status == 0) {
      refreshed_status = "待审核";
    } else if (aggregated_status == 1) {
      refreshed_status = "已授权";
    } else if (aggregated_status == 2) {
      refreshed_status = "已拒绝";
    }
    if (!refreshed_status.empty() && refreshed_status != audit.status) {
      audit.status = refreshed_status;
      audit_changed = true;
    }
  }

  if (audit_changed || file_items_changed) {
    if (!db.CreateAudit(audit)) {
      output::PrintWarning("更新本地" + apply_label + "失败: " + audit.apply_code);
    }
  }
}

std::string BuildAclJson(const std::vector<api_client::Client::ApplyFile>& files) {
  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "[";
  for (size_t i = 0; i < files.size(); ++i) {
    if (i > 0) {
      ss << ",";
    }
    const auto& f = files[i];
    ss << "{"
       << "\"file_code\":\"" << json_helper::EscapeJsonString(f.file_code) << "\","
       << "\"file_name\":\"" << json_helper::EscapeJsonString(f.file_name) << "\","
       << "\"file_path\":\"" << json_helper::EscapeJsonString(f.file_path) << "\","
       << "\"file_hash\":\"" << json_helper::EscapeJsonString(f.file_hash) << "\","
       << "\"file_size\":" << f.file_size << ","
       << "\"is_master\":" << f.is_master << "}";
  }
  ss << "]";
  return ss.str();
}

std::vector<api_client::Client::ApplyFile> ParseAclFiles(const std::string& acl_json) {
  std::vector<api_client::Client::ApplyFile> files;
  if (acl_json.empty()) {
    return files;
  }
  auto items = json_helper::ParseJsonArray(acl_json);
  for (const auto& item : items) {
    api_client::Client::ApplyFile f;
    auto it_code = item.find("file_code");
    if (it_code != item.end()) {
      f.file_code = it_code->second;
    }
    auto it_name = item.find("file_name");
    if (it_name != item.end()) {
      f.file_name = it_name->second;
    }
    auto it_path = item.find("file_path");
    if (it_path != item.end()) {
      f.file_path = it_path->second;
    }
    auto it_hash = item.find("file_hash");
    if (it_hash != item.end()) {
      f.file_hash = it_hash->second;
    }
    auto it_size = item.find("file_size");
    if (it_size != item.end() && !it_size->second.empty()) {
      long long file_size = 0;
      if (utils::TryParseLongLong(it_size->second, &file_size)) {
        f.file_size = file_size;
      }
    }
    auto it_master = item.find("is_master");
    if (it_master != item.end() && !it_master->second.empty()) {
      int is_master = -1;
      if (utils::TryParseInt(it_master->second, &is_master)) {
        f.is_master = is_master;
      }
    }
    if (!f.file_path.empty()) {
      files.push_back(f);
    }
  }
  return files;
}

std::string NormalizeWhitelistPathForMatch(const std::string& path) {
  if (path.empty()) {
    return "";
  }
  return utils::NormalizePath(path);
}

const FileItem* GetWhitelistAuditMainItem(const Audit& audit) {
  if (audit.apply_type != 1 || audit.file_items.empty()) {
    return nullptr;
  }
  for (const auto& item : audit.file_items) {
    if (item.is_master == 1) {
      return &item;
    }
  }
  return &audit.file_items.front();
}

FileItem* GetWhitelistAuditMainItem(Audit& audit) {
  if (audit.apply_type != 1 || audit.file_items.empty()) {
    return nullptr;
  }
  for (auto& item : audit.file_items) {
    if (item.is_master == 1) {
      return &item;
    }
  }
  return &audit.file_items.front();
}

const Audit* FindLatestMatchingWhitelistAudit(const std::vector<Audit>& audits,
                                              const api_client::Client::ApplyFile& acl_file) {
  auto find_match = [&](const auto& matcher) -> const Audit* {
    for (const auto& audit : audits) {
      const FileItem* main_item = GetWhitelistAuditMainItem(audit);
      if (!main_item) {
        continue;
      }
      if (matcher(*main_item)) {
        return &audit;
      }
    }
    return nullptr;
  };

  if (!acl_file.file_code.empty()) {
    const Audit* audit = find_match([&](const FileItem& main_item) {
      return !main_item.file_code.empty() && main_item.file_code == acl_file.file_code;
    });
    if (audit) {
      return audit;
    }
  }

  if (!acl_file.file_hash.empty()) {
    const Audit* audit = find_match([&](const FileItem& main_item) {
      return !main_item.file_hash.empty() && main_item.file_hash == acl_file.file_hash;
    });
    if (audit) {
      return audit;
    }
  }

  std::string normalized_acl_path = NormalizeWhitelistPathForMatch(acl_file.file_path);
  if (!normalized_acl_path.empty()) {
    const Audit* audit = find_match([&](const FileItem& main_item) {
      return !main_item.file_path.empty() &&
             NormalizeWhitelistPathForMatch(main_item.file_path) == normalized_acl_path;
    });
    if (audit) {
      return audit;
    }
  }

  return nullptr;
}

struct EffectiveWhitelistAclResult {
  std::vector<api_client::Client::ApplyFile> files;
  bool pruned_rejected = false;
};

// Local ACL can retain historical whitelist requests. For mutation commands, treat paths whose
// latest matching whitelist audit is rejected as stale and ignore them.
EffectiveWhitelistAclResult BuildEffectiveWhitelistAcl(
    const std::vector<api_client::Client::ApplyFile>& acl_files, const std::vector<Audit>& audits) {
  EffectiveWhitelistAclResult result;
  result.files.reserve(acl_files.size());

  for (const auto& acl_file : acl_files) {
    const Audit* latest_audit = FindLatestMatchingWhitelistAudit(audits, acl_file);
    if (latest_audit && latest_audit->status == "已拒绝") {
      result.pruned_rejected = true;
      continue;
    }
    result.files.push_back(acl_file);
  }

  return result;
}

std::string ResolveWhitelistFilePath(
    const std::vector<api_client::Client::ApplyFile>& acl_files,
    const api_client::Client::InstanceApplyFileListItem& remote_file) {
  if (!remote_file.file_code.empty()) {
    for (const auto& acl_file : acl_files) {
      if (acl_file.file_code == remote_file.file_code && !acl_file.file_path.empty()) {
        return acl_file.file_path;
      }
    }
  }

  if (!remote_file.file_hash.empty()) {
    for (const auto& acl_file : acl_files) {
      if (acl_file.file_hash == remote_file.file_hash && !acl_file.file_path.empty()) {
        return acl_file.file_path;
      }
    }
  }

  std::string matched_path;
  if (!remote_file.file_name.empty()) {
    for (const auto& acl_file : acl_files) {
      std::string acl_name =
          acl_file.file_name.empty() ? utils::GetFileName(acl_file.file_path) : acl_file.file_name;
      if (acl_name != remote_file.file_name || acl_file.file_path.empty()) {
        continue;
      }
      if (!matched_path.empty() && matched_path != acl_file.file_path) {
        return "";
      }
      matched_path = acl_file.file_path;
    }
  }

  return matched_path;
}

void BuildSyncedApplyFileItemsForInstanceShow(
    const Audit* existing_audit, const DomainInstance& instance, int apply_type,
    const std::vector<api_client::Client::InstanceApplyFileListItem>& remote_files,
    std::vector<FileItem>& file_items, long long& total_file_size) {
  std::map<std::string, const FileItem*> local_by_code;
  if (existing_audit) {
    for (const auto& item : existing_audit->file_items) {
      if (!item.file_code.empty()) {
        local_by_code[item.file_code] = &item;
      }
    }
  }

  auto acl_files = ParseAclFiles(instance.acl);
  file_items.clear();
  file_items.reserve(remote_files.size());
  total_file_size = 0;

  for (const auto& remote_file : remote_files) {
    FileItem item;
    item.file_code = remote_file.file_code;
    item.file_name = remote_file.file_name;
    item.file_hash = remote_file.file_hash;
    item.file_size = remote_file.file_size;
    total_file_size += remote_file.file_size;

    auto local_it = local_by_code.find(remote_file.file_code);
    if (local_it != local_by_code.end()) {
      const auto& local_item = *local_it->second;
      item.file_path = local_item.file_path;
      item.approve_sig = local_item.approve_sig;
      item.status = local_item.status;
      item.is_master = local_item.is_master;
      item.kernel_submitted = local_item.kernel_submitted;
    }

    if (!remote_file.file_path.empty()) {
      item.file_path = remote_file.file_path;
    }
    if (apply_type == 1 && item.file_path.empty()) {
      item.file_path = ResolveWhitelistFilePath(acl_files, remote_file);
    }
    if (!remote_file.approve_sign.empty() && !IsNullLiteral(remote_file.approve_sign)) {
      item.approve_sig = remote_file.approve_sign;
    }
    if (remote_file.is_master >= 0) {
      item.is_master = remote_file.is_master;
    }
    if (apply_type == 2) {
      item.status = export_audit_utils::FileStatusFromBackend(remote_file.is_approved);
    }

    file_items.push_back(item);
  }

  if (apply_type == 2) {
    export_audit_utils::EnsurePendingFileStatuses(file_items);
  }
}

struct InstanceApplyGroup {
  std::string apply_code;
  std::string apply_time;
  std::string auth_user_id;
  std::vector<api_client::Client::InstanceApplyListItem> items;
};

bool SyncInstanceApplyAuditsForShow(Database& db, api_client::Client& api, const std::string& token,
                                    const DomainInstance& instance, int apply_type,
                                    const std::string& apply_label) {
  if (token.empty() || instance.domain_code.empty() || instance.instance_code.empty()) {
    return false;
  }

  auto list_result = api.ListInstanceApplies(token, apply_type, instance.domain_code, 1, -1,
                                             instance.instance_code);
  if (!list_result.ok) {
    std::string warning =
        "调用 /api/instanceApply/list 失败，使用本地" + apply_label + ": " + instance.instance_code;
    if (!list_result.error.empty()) {
      warning += ": " + list_result.error;
    }
    output::PrintWarning(warning);
    return false;
  }

  std::vector<InstanceApplyGroup> grouped_items;
  std::map<std::string, size_t> group_index_by_apply_code;
  for (const auto& item : list_result.items) {
    if (item.apply_code.empty()) {
      continue;
    }
    auto it = group_index_by_apply_code.find(item.apply_code);
    if (it == group_index_by_apply_code.end()) {
      group_index_by_apply_code[item.apply_code] = grouped_items.size();
      grouped_items.push_back({item.apply_code, item.apply_time, item.auth_user_id, {}});
      it = group_index_by_apply_code.find(item.apply_code);
    }
    grouped_items[it->second].items.push_back(item);
  }

  for (const auto& grouped : grouped_items) {
    auto local_audit = db.GetAuditByApplyCode(grouped.apply_code);

    auto files_result = api.ListInstanceApplyFiles(token, grouped.apply_code, 1, -1);
    if (!files_result.ok) {
      std::string warning =
          "调用 /api/instanceApply/files 失败，使用本地" + apply_label + ": " + grouped.apply_code;
      if (!files_result.error.empty()) {
        warning += ": " + files_result.error;
      }
      output::PrintWarning(warning);
      continue;
    }

    Audit audit = local_audit ? *local_audit : Audit();
    audit.apply_code = grouped.apply_code;
    audit.apply_type = apply_type;
    audit.instance_code = instance.instance_code;
    audit.domain_code = instance.domain_code;
    audit.applicant =
        ChooseApplicant(grouped.auth_user_id, (local_audit && !local_audit->applicant.empty())
                                                  ? local_audit->applicant
                                                  : instance.creator);
    audit.apply_time = grouped.apply_time.empty() ? audit.apply_time : grouped.apply_time;
    if (audit.apply_time.empty()) {
      output::PrintWarning("后端" + apply_label + "缺少申请时间，跳过同步: " + grouped.apply_code);
      continue;
    }

    std::vector<FileItem> file_items;
    long long total_file_size = 0;
    BuildSyncedApplyFileItemsForInstanceShow(local_audit.get(), instance, apply_type,
                                             files_result.items, file_items, total_file_size);

    audit.file_items = file_items;
    audit.file_count = static_cast<int>(file_items.size());
    audit.total_file_size = total_file_size;
    if (apply_type == 2) {
      audit.status = export_audit_utils::AggregateApplyStatus(audit.file_items);
    } else {
      audit.status =
          AggregateWhitelistApplyStatus(AggregateWhitelistApplyState(files_result.items));
    }
    if (audit.status.empty()) {
      audit.status = local_audit ? local_audit->status : "待审核";
    }

    if (!db.CreateAudit(audit)) {
      output::PrintWarning("更新本地" + apply_label + "失败: " + grouped.apply_code);
    }
  }

  return true;
}

bool PersistAuditFileItemsForAutoSubmit(Database& db, const Audit& audit,
                                        const std::string& failure_context) {
  if (audit.apply_code.empty()) {
    output::PrintWarning(failure_context + ": 申请编号为空");
    return false;
  }
  if (!db.UpdateAuditFileItemsByApplyCode(audit.apply_code, audit.file_items)) {
    output::PrintWarning(failure_context + ": 更新本地申请文件状态失败(" + audit.apply_code + ")");
    return false;
  }
  return true;
}

std::string DisplayAutoSubmitFileName(const FileItem& item) {
  if (!item.file_name.empty()) {
    return item.file_name;
  }
  if (!item.file_path.empty()) {
    return utils::GetFileName(item.file_path);
  }
  return "-";
}

std::string DisplayAutoSubmitPath(const FileItem& item) {
  return item.file_path.empty() ? "-" : item.file_path;
}

std::string DisplayAutoSubmitApplyTime(const Audit& audit) {
  return audit.apply_time.empty() ? "-" : audit.apply_time;
}

bool IsWhitelistAuditEligibleForAutoSubmit(const Audit& audit) {
  const FileItem* main_item = GetWhitelistAuditMainItem(audit);
  return audit.status == "已授权" && main_item != nullptr && !main_item->kernel_submitted;
}

bool IsExportItemEligibleForAutoSubmit(const FileItem& item) {
  return export_audit_utils::NormalizeFileStatus(item.status) == "已授权" && !item.kernel_submitted;
}

AutoSubmitResultEntry BuildWhitelistAutoSubmitEntry(const Audit& audit) {
  AutoSubmitResultEntry entry;
  entry.apply_type_label = "应用白名单";
  entry.apply_code = audit.apply_code.empty() ? "-" : audit.apply_code;
  entry.apply_time = DisplayAutoSubmitApplyTime(audit);

  if (const FileItem* main_item = GetWhitelistAuditMainItem(audit)) {
    entry.file_code = main_item->file_code.empty() ? "-" : main_item->file_code;
    entry.name = DisplayAutoSubmitFileName(*main_item);
    entry.path = DisplayAutoSubmitPath(*main_item);
  } else {
    entry.file_code = "-";
    entry.name = "-";
    entry.path = "-";
  }

  return entry;
}

AutoSubmitResultEntry BuildWhitelistAutoSubmitEntry(const Audit& audit,
                                                    const FileItem* override_item) {
  AutoSubmitResultEntry entry = BuildWhitelistAutoSubmitEntry(audit);
  if (!override_item) {
    return entry;
  }
  entry.file_code = override_item->file_code.empty() ? "-" : override_item->file_code;
  entry.name = DisplayAutoSubmitFileName(*override_item);
  entry.path = DisplayAutoSubmitPath(*override_item);
  return entry;
}

AutoSubmitResultEntry BuildExportAutoSubmitEntry(const Audit& audit, const FileItem& item) {
  AutoSubmitResultEntry entry;
  entry.apply_type_label = "文件导出";
  entry.apply_code = audit.apply_code.empty() ? "-" : audit.apply_code;
  entry.file_code = item.file_code.empty() ? "-" : item.file_code;
  entry.name = DisplayAutoSubmitFileName(item);
  entry.path = DisplayAutoSubmitPath(item);
  entry.apply_time = DisplayAutoSubmitApplyTime(audit);
  return entry;
}

void AppendWhitelistFailuresForEligibleAudits(const std::vector<Audit>& audits,
                                              const std::string& reason,
                                              AutoSubmitSummary& summary) {
  for (const auto& audit : audits) {
    if (!IsWhitelistAuditEligibleForAutoSubmit(audit)) {
      continue;
    }
    AutoSubmitResultEntry entry = BuildWhitelistAutoSubmitEntry(audit);
    entry.failure_reason = reason;
    summary.failure_entries.push_back(entry);
  }
}

void AppendExportFailuresForEligibleItems(const std::vector<Audit>& audits,
                                          const std::string& reason, AutoSubmitSummary& summary) {
  for (const auto& audit : audits) {
    for (const auto& item : audit.file_items) {
      if (!IsExportItemEligibleForAutoSubmit(item)) {
        continue;
      }
      AutoSubmitResultEntry entry = BuildExportAutoSubmitEntry(audit, item);
      entry.failure_reason = reason;
      summary.failure_entries.push_back(entry);
    }
  }
}

void PrintAutoSubmitResultsTable(const std::string& title,
                                 const std::vector<AutoSubmitResultEntry>& entries,
                                 bool include_failure_reason) {
  output::PrintSectionHeader(title);
  if (entries.empty()) {
    output::PrintInfo(include_failure_reason ? "暂无验证失败的授权项。" : "暂无验证成功的授权项。");
    return;
  }

  TablePrinter table;
  if (include_failure_reason) {
    table.SetHeaders({"#", "类型", "申请编号", "文件编号", "名称", "路径", "申请时间", "失败原因"});
  } else {
    table.SetHeaders({"#", "类型", "申请编号", "文件编号", "名称", "路径", "申请时间"});
  }

  for (size_t i = 0; i < entries.size(); ++i) {
    const auto& entry = entries[i];
    std::vector<std::string> row = {std::to_string(i + 1),
                                    entry.apply_type_label,
                                    entry.apply_code,
                                    entry.file_code.empty() ? "-" : entry.file_code,
                                    entry.name.empty() ? "-" : entry.name,
                                    entry.path.empty() ? "-" : entry.path,
                                    entry.apply_time.empty() ? "-" : entry.apply_time};
    if (include_failure_reason) {
      row.push_back(entry.failure_reason.empty() ? "-" : entry.failure_reason);
    }
    table.AddRow(row);
  }

  table.Print();
}

void PrintAutoSubmitSummary(const AutoSubmitSummary& summary) {
  PrintAutoSubmitResultsTable("验证成功的授权列表", summary.success_entries, false);
  if (!summary.success_entries.empty()) {
    std::cout << "【验证成功的授权项可继续后续业务流程。】" << std::endl;
  }
  PrintAutoSubmitResultsTable("验证失败的授权列表", summary.failure_entries, true);
}

bool VerifyWhitelistAuditForKernelSubmit(const Audit& audit, const std::string& public_key,
                                         std::string& error) {
  error.clear();
  if (audit.file_items.empty()) {
    error = "申请未包含文件列表";
    return false;
  }
  if (audit.status != "已授权") {
    error = "申请状态为 \"" + audit.status + "\"";
    return false;
  }
  if (public_key.empty()) {
    error = "安全域公钥为空";
    return false;
  }

  for (const auto& item : audit.file_items) {
    std::string file_display =
        item.file_path.empty() ? (item.file_name.empty() ? "-" : item.file_name) : item.file_path;
    if (item.file_hash.empty()) {
      error = "存在空的 file_hash: " + file_display;
      return false;
    }
    if (item.approve_sig.empty()) {
      error = "存在空的 approve_sig: " + file_display;
      return false;
    }

    std::string verify_error;
    if (!VerifyApproveSignatureDirect(item.approve_sig, item.file_hash, public_key, verify_error)) {
      error = "签名验证不通过: " + file_display + " (" + verify_error + ")";
      return false;
    }
  }

  const FileItem* main_item = GetWhitelistAuditMainItem(audit);
  if (!main_item) {
    error = "申请未包含主程序";
    return false;
  }
  if (main_item->file_path.empty()) {
    error = "主程序缺少 file_path";
    return false;
  }
  return true;
}

bool VerifyExportItemForKernelSubmit(const FileItem& item, const std::string& public_key,
                                     std::string& error) {
  error.clear();
  if (item.file_code.empty()) {
    error = "缺少 file_code";
    return false;
  }
  if (item.file_path.empty()) {
    error = "缺少 file_path";
    return false;
  }
  if (item.file_hash.empty()) {
    error = "缺少 file_hash";
    return false;
  }
  if (item.approve_sig.empty()) {
    error = "缺少 approve_sig";
    return false;
  }

  std::string verify_error;
  if (!encrypt_utils::VerifyApproveSign(item.approve_sig, item.file_hash, public_key,
                                        verify_error)) {
    error = "签名验证不通过(" + item.file_path + "): " + verify_error;
    return false;
  }
  return true;
}

void AutoSubmitWhitelistAuditsForShow(Database& db, const DomainInstance& instance,
                                      const Domain* domain, std::vector<Audit>& audits,
                                      AutoSubmitSummary& summary) {
  if (!domain) {
    AppendWhitelistFailuresForEligibleAudits(audits, "未找到实例所属安全域", summary);
    return;
  }

  const int trammel_domain_id = ParseTrammelDomainId(instance.extra);
  if (trammel_domain_id <= 0) {
    AppendWhitelistFailuresForEligibleAudits(audits, "实例缺少有效的 trammel_domain_id", summary);
    return;
  }

  for (auto& audit : audits) {
    if (!IsWhitelistAuditEligibleForAutoSubmit(audit)) {
      continue;
    }

    FileItem* main_item = nullptr;
    for (auto& item : audit.file_items) {
      if (item.is_master == 1) {
        main_item = &item;
        break;
      }
    }
    if (!main_item && !audit.file_items.empty()) {
      main_item = &audit.file_items.front();
    }
    if (!main_item) {
      continue;
    }
    AutoSubmitResultEntry entry = BuildWhitelistAutoSubmitEntry(audit);

    std::string verify_error;
    if (!VerifyWhitelistAuditForKernelSubmit(audit, domain->public_key, verify_error)) {
      entry.failure_reason = verify_error;
      summary.failure_entries.push_back(entry);
      continue;
    }

    std::string ioctl_error;
    if (!AddProcWhitelistByIoctl(trammel_domain_id, main_item->file_path, main_item->file_hash,
                                 ioctl_error)) {
      entry.failure_reason = ioctl_error;
      summary.failure_entries.push_back(entry);
      continue;
    }

    main_item->kernel_submitted = true;
    PersistAuditFileItemsForAutoSubmit(db, audit, "自动提交应用白名单申请失败");
    summary.success_entries.push_back(entry);
  }
}

void AutoSubmitExportAuditsForShow(Database& db, const Domain* domain, std::vector<Audit>& audits,
                                   AutoSubmitSummary& summary) {
  if (!domain) {
    AppendExportFailuresForEligibleItems(audits, "未找到实例所属安全域", summary);
    return;
  }
  if (domain->public_key.empty()) {
    AppendExportFailuresForEligibleItems(audits, "安全域公钥为空", summary);
    return;
  }

  for (auto& audit : audits) {
    if (audit.file_items.empty()) {
      continue;
    }

    for (auto& item : audit.file_items) {
      if (!IsExportItemEligibleForAutoSubmit(item)) {
        continue;
      }

      AutoSubmitResultEntry entry = BuildExportAutoSubmitEntry(audit, item);
      std::string verify_error;
      if (!VerifyExportItemForKernelSubmit(item, domain->public_key, verify_error)) {
        entry.failure_reason = verify_error;
        summary.failure_entries.push_back(entry);
        continue;
      }

      std::string ioctl_error;
      if (!AddFileWhitelistByIoctl(item.file_path, item.file_hash, ioctl_error)) {
        entry.failure_reason = ioctl_error;
        summary.failure_entries.push_back(entry);
        continue;
      }

      item.kernel_submitted = true;
      PersistAuditFileItemsForAutoSubmit(db, audit, "自动提交文件导出申请失败");
      summary.success_entries.push_back(entry);
    }
  }
}

std::string PayerFromPayTypeForAutoSubmit(int pay_type) {
  if (pay_type == 1) {
    return "创建者";
  }
  if (pay_type == 2) {
    return "使用者";
  }
  return "创建者";
}

std::string DomainStatusFromBackendForAutoSubmit(int status) {
  if (status == 1) {
    return "运行中";
  }
  if (status == 0) {
    return "已关闭";
  }
  return "未知";
}

const FileItem* FindAuditFileItemByCode(const Audit& audit, const std::string& file_code) {
  if (file_code.empty()) {
    return nullptr;
  }
  for (const auto& item : audit.file_items) {
    if (item.file_code == file_code) {
      return &item;
    }
  }
  return nullptr;
}

FileItem* FindAuditFileItemByCode(Audit& audit, const std::string& file_code) {
  if (file_code.empty()) {
    return nullptr;
  }
  for (auto& item : audit.file_items) {
    if (item.file_code == file_code) {
      return &item;
    }
  }
  return nullptr;
}

bool EnsureDomainForAutoSubmit(Database& db, api_client::Client& api, const std::string& token,
                               const std::string& domain_code, Domain& domain, std::string& error) {
  error.clear();
  if (domain_code.empty()) {
    error = "缺少 domainCode";
    return false;
  }

  auto local_domain = db.GetDomain(domain_code);
  if (local_domain && !local_domain->public_key.empty()) {
    domain = *local_domain;
    return true;
  }

  if (!api.Enabled()) {
    error = "后端接口未启用，无法调用 /api/domain/detail";
    return false;
  }
  if (token.empty()) {
    error = "未获取到token，无法调用 /api/domain/detail";
    return false;
  }

  auto detail_result = api.DetailDomainInfo(token, domain_code);
  if (!detail_result.ok) {
    error = "调用 /api/domain/detail 失败: " + domain_code;
    if (!detail_result.error.empty()) {
      error += ": " + detail_result.error;
    }
    return false;
  }

  domain = local_domain ? *local_domain : Domain();
  if (!detail_result.domain_code.empty()) {
    domain.domain_code = detail_result.domain_code;
  }
  if (!detail_result.domain_name.empty()) {
    domain.name = detail_result.domain_name;
  }
  if (!detail_result.domain_public_key.empty()) {
    domain.public_key = detail_result.domain_public_key;
  }
  if (!detail_result.auth_user_id.empty()) {
    domain.creator = detail_result.auth_user_id;
  }
  domain.description = detail_result.remarks;
  domain.status = DomainStatusFromBackendForAutoSubmit(detail_result.domain_status);
  domain.payer = PayerFromPayTypeForAutoSubmit(detail_result.pay_type);
  if (!detail_result.create_time.empty()) {
    domain.created_at = detail_result.create_time;
  }
  if (domain.name.empty()) {
    domain.name = domain.domain_code;
  }
  if (domain.created_at.empty()) {
    domain.created_at = utils::GetCurrentTimestamp();
  }
  domain.updated_at = utils::GetCurrentTimestamp();
  domain.visible_users = detail_result.visible_users;
  for (auto& visible_user : domain.visible_users) {
    visible_user.domain_code = domain.domain_code;
  }

  if (domain.domain_code.empty() || domain.name.empty() || domain.creator.empty() ||
      domain.status.empty() || domain.payer.empty() || domain.public_key.empty() ||
      domain.created_at.empty() || domain.updated_at.empty()) {
    error = "安全域详情缺少必要字段";
    return false;
  }

  if (!db.UpsertDomainCache(domain)) {
    output::PrintWarning("更新本地安全域缓存失败，使用刷新后的内存数据继续自动提交: " +
                         domain.domain_code);
  }

  return true;
}

bool IsRunningInstanceStatus(const std::string& status) { return status == "运行中"; }

bool IsUnknownInstanceStatus(const std::string& status) {
  return status.empty() || status == "未知";
}

void PopulateAutoSubmitInstanceFromDetail(
    const api_client::Client::InstanceDetailResult& detail_result,
    const ApplyAutoSubmitTarget& target, const std::string& current_user,
    DomainInstance& instance) {
  if (instance.instance_code.empty()) {
    instance.instance_code = target.instance_code;
  }
  if (instance.domain_code.empty() && !target.domain_code.empty()) {
    instance.domain_code = target.domain_code;
  }
  if (instance.creator.empty() && !current_user.empty()) {
    instance.creator = current_user;
  }
  ApplyInstanceDetailToLocalInstance(detail_result, instance);
  if (instance.name.empty()) {
    instance.name = instance.instance_code;
  }
  if (instance.status.empty()) {
    instance.status = InstanceStatusFromBackend(detail_result.instance.instance_status);
  }
  if (instance.status.empty()) {
    instance.status = "未知";
  }
  if (instance.creator.empty()) {
    instance.creator = current_user.empty() ? "-" : current_user;
  }
}

void PersistAutoSubmitInstanceCache(Database& db, const DomainInstance& instance,
                                    const std::string& warning_context) {
  DomainInstance refreshed = instance;
  if (!db.SaveDomainInstance(refreshed)) {
    output::PrintWarning(warning_context + refreshed.instance_code);
  }
}

enum class MessageAutoSubmitInstanceGateResult { kEligible, kSkip, kError };

MessageAutoSubmitInstanceGateResult ResolveRunningInstanceForMessageAutoSubmit(
    Database& db, api_client::Client& api, const std::string& token,
    const std::string& current_user, const ApplyAutoSubmitTarget& target, std::string& error) {
  error.clear();
  if (target.instance_code.empty()) {
    error = "缺少 instanceCode";
    return MessageAutoSubmitInstanceGateResult::kError;
  }

  auto local_instance = db.GetDomainInstance(target.instance_code);
  if (local_instance) {
    if (IsRunningInstanceStatus(local_instance->status)) {
      return MessageAutoSubmitInstanceGateResult::kEligible;
    }
    if (!IsUnknownInstanceStatus(local_instance->status)) {
      return MessageAutoSubmitInstanceGateResult::kSkip;
    }
  }

  if (!api.Enabled()) {
    error = "后端接口未启用，无法调用 /api/instance/detail";
    return MessageAutoSubmitInstanceGateResult::kError;
  }
  if (token.empty()) {
    error = "未获取到token，无法调用 /api/instance/detail";
    return MessageAutoSubmitInstanceGateResult::kError;
  }

  auto detail_result = api.DetailDomainInstance(token, target.instance_code);
  if (!detail_result.ok) {
    if (IsInstanceMissingOnBackend(detail_result)) {
      if (local_instance) {
        DeleteStaleLocalInstance(db, *local_instance);
      }
      return MessageAutoSubmitInstanceGateResult::kSkip;
    }

    error = "调用 /api/instance/detail 失败: " + target.instance_code;
    if (!detail_result.error.empty()) {
      error += ": " + detail_result.error;
    }
    return MessageAutoSubmitInstanceGateResult::kError;
  }

  DomainInstance refreshed = local_instance ? *local_instance : DomainInstance();
  PopulateAutoSubmitInstanceFromDetail(detail_result, target, current_user, refreshed);
  PersistAutoSubmitInstanceCache(db, refreshed,
                                 "更新本地实例缓存失败，使用刷新后的内存数据继续自动提交: ");
  if (!IsRunningInstanceStatus(refreshed.status)) {
    return MessageAutoSubmitInstanceGateResult::kSkip;
  }
  return MessageAutoSubmitInstanceGateResult::kEligible;
}

bool EnsureInstanceForAutoSubmit(Database& db, api_client::Client& api, const std::string& token,
                                 const std::string& current_user,
                                 const ApplyAutoSubmitTarget& target,
                                 bool require_trammel_domain_id, DomainInstance& instance,
                                 std::string& error) {
  error.clear();
  if (target.instance_code.empty()) {
    error = "缺少 instanceCode";
    return false;
  }

  auto local_instance = db.GetDomainInstance(target.instance_code);
  if (local_instance) {
    instance = *local_instance;
    if (!target.domain_code.empty() && instance.domain_code.empty()) {
      instance.domain_code = target.domain_code;
    }
    if (!require_trammel_domain_id || ParseTrammelDomainId(instance.extra) > 0) {
      return true;
    }
  }

  if (!api.Enabled()) {
    error = "后端接口未启用，无法调用 /api/instance/detail";
    return false;
  }
  if (token.empty()) {
    error = "未获取到token，无法调用 /api/instance/detail";
    return false;
  }

  auto detail_result = api.DetailDomainInstance(token, target.instance_code);
  if (!detail_result.ok) {
    error = "调用 /api/instance/detail 失败: " + target.instance_code;
    if (!detail_result.error.empty()) {
      error += ": " + detail_result.error;
    }
    return false;
  }

  instance = local_instance ? *local_instance : DomainInstance();
  PopulateAutoSubmitInstanceFromDetail(detail_result, target, current_user, instance);
  PersistAutoSubmitInstanceCache(db, instance,
                                 "更新本地实例缓存失败，使用刷新后的内存数据继续自动提交: ");

  if (require_trammel_domain_id && ParseTrammelDomainId(instance.extra) <= 0) {
    error = "实例缺少有效的 trammel_domain_id";
    return false;
  }
  return true;
}

bool RefreshAuditForAutoSubmit(Database& db, api_client::Client& api, const std::string& token,
                               const std::string& current_user, const DomainInstance& instance,
                               const ApplyAutoSubmitTarget& target, Audit& audit,
                               std::string& error) {
  error.clear();
  auto local_audit = db.GetAuditByApplyCode(target.apply_code);
  audit = local_audit ? *local_audit : Audit();
  audit.apply_code = target.apply_code;
  audit.apply_type = target.apply_type;
  audit.instance_code = target.instance_code;
  if (!target.domain_code.empty()) {
    audit.domain_code = target.domain_code;
  } else if (!instance.domain_code.empty()) {
    audit.domain_code = instance.domain_code;
  }
  if (audit.applicant.empty()) {
    audit.applicant = current_user;
  }
  if (!target.apply_time.empty()) {
    audit.apply_time = target.apply_time;
  }
  if (audit.apply_time.empty()) {
    audit.apply_time = utils::GetCurrentTimestamp();
  }
  if (audit.status.empty()) {
    audit.status = "待审核";
  }

  if (!api.Enabled() || token.empty()) {
    if (local_audit) {
      return true;
    }
    error = api.Enabled() ? "未获取到token，无法调用 /api/instanceApply/files"
                          : "后端接口未启用，无法调用 /api/instanceApply/files";
    return false;
  }

  auto files_result = api.ListInstanceApplyFiles(token, target.apply_code, 1, -1);
  if (!files_result.ok) {
    if (local_audit) {
      std::string warning =
          "调用 /api/instanceApply/files 失败，使用本地申请状态: " + target.apply_code;
      if (!files_result.error.empty()) {
        warning += ": " + files_result.error;
      }
      output::PrintWarning(warning);
      return true;
    }
    error = "调用 /api/instanceApply/files 失败(applyCode=" + target.apply_code + ")";
    if (!files_result.error.empty()) {
      error += ": " + files_result.error;
    }
    return false;
  }

  std::vector<FileItem> file_items;
  long long total_file_size = 0;
  BuildSyncedApplyFileItemsForInstanceShow(local_audit.get(), instance, target.apply_type,
                                           files_result.items, file_items, total_file_size);
  audit.file_items = file_items;
  audit.file_count = static_cast<int>(file_items.size());
  audit.total_file_size = total_file_size;
  if (target.apply_type == 2) {
    audit.status = export_audit_utils::AggregateApplyStatus(audit.file_items);
  } else {
    audit.status = AggregateWhitelistApplyStatus(AggregateWhitelistApplyState(files_result.items));
  }
  if (audit.status.empty()) {
    audit.status = local_audit ? local_audit->status : "待审核";
  }

  if (!db.CreateAudit(audit)) {
    error = "更新本地申请缓存失败: " + target.apply_code;
    return false;
  }

  return true;
}

void AppendAutoSubmitFailure(AutoSubmitSummary& summary, const AutoSubmitResultEntry& base_entry,
                             const std::string& reason) {
  AutoSubmitResultEntry entry = base_entry;
  entry.failure_reason = reason;
  summary.failure_entries.push_back(entry);
}

void AutoSubmitWhitelistAuditForTarget(Database& db, const DomainInstance* instance,
                                       const Domain* domain, Audit& audit,
                                       AutoSubmitSummary& summary) {
  AutoSubmitResultEntry base_entry = BuildWhitelistAutoSubmitEntry(audit);
  const FileItem* main_item = GetWhitelistAuditMainItem(audit);
  if (!main_item) {
    AppendAutoSubmitFailure(summary, base_entry, "申请未包含主程序");
    return;
  }
  if (main_item->kernel_submitted) {
    return;
  }
  if (audit.status != "已授权") {
    AppendAutoSubmitFailure(summary, base_entry, "申请状态为 \"" + audit.status + "\"");
    return;
  }
  if (!instance) {
    AppendAutoSubmitFailure(summary, base_entry, "未找到安全域实例");
    return;
  }
  if (!domain) {
    AppendAutoSubmitFailure(summary, base_entry, "未找到实例所属安全域");
    return;
  }
  const int trammel_domain_id = ParseTrammelDomainId(instance->extra);
  if (trammel_domain_id <= 0) {
    AppendAutoSubmitFailure(summary, base_entry, "实例缺少有效的 trammel_domain_id");
    return;
  }

  std::string verify_error;
  if (!VerifyWhitelistAuditForKernelSubmit(audit, domain->public_key, verify_error)) {
    AppendAutoSubmitFailure(summary, base_entry, verify_error);
    return;
  }

  FileItem* main_item_mut = GetWhitelistAuditMainItem(audit);
  if (!main_item_mut) {
    AppendAutoSubmitFailure(summary, base_entry, "申请未包含主程序");
    return;
  }

  std::string ioctl_error;
  if (!AddProcWhitelistByIoctl(trammel_domain_id, main_item_mut->file_path,
                               main_item_mut->file_hash, ioctl_error)) {
    AppendAutoSubmitFailure(summary, base_entry, ioctl_error);
    return;
  }

  main_item_mut->kernel_submitted = true;
  PersistAuditFileItemsForAutoSubmit(db, audit, "自动提交应用白名单申请失败");
  summary.success_entries.push_back(base_entry);
}

void AutoSubmitExportAuditForTarget(Database& db, const Domain* domain,
                                    const std::string& target_file_code, Audit& audit,
                                    AutoSubmitSummary& summary) {
  const FileItem* target_item =
      target_file_code.empty() ? nullptr : FindAuditFileItemByCode(audit, target_file_code);
  AutoSubmitResultEntry base_entry = target_item ? BuildExportAutoSubmitEntry(audit, *target_item)
                                                 : BuildExportAutoSubmitEntry(audit, FileItem());
  if (target_file_code.empty()) {
    AppendAutoSubmitFailure(summary, base_entry, "缺少 fileCode");
    return;
  }
  if (!target_item) {
    AppendAutoSubmitFailure(summary, base_entry, "未找到消息对应的 fileCode");
    return;
  }
  if (target_item->kernel_submitted) {
    return;
  }
  if (export_audit_utils::NormalizeFileStatus(target_item->status) != "已授权") {
    AppendAutoSubmitFailure(summary, base_entry, "文件状态为 \"" + target_item->status + "\"");
    return;
  }
  if (!domain) {
    AppendAutoSubmitFailure(summary, base_entry, "未找到实例所属安全域");
    return;
  }
  if (domain->public_key.empty()) {
    AppendAutoSubmitFailure(summary, base_entry, "安全域公钥为空");
    return;
  }

  std::string verify_error;
  if (!VerifyExportItemForKernelSubmit(*target_item, domain->public_key, verify_error)) {
    AppendAutoSubmitFailure(summary, base_entry, verify_error);
    return;
  }

  FileItem* target_item_mut = FindAuditFileItemByCode(audit, target_file_code);
  if (!target_item_mut) {
    AppendAutoSubmitFailure(summary, base_entry, "未找到消息对应的 fileCode");
    return;
  }

  std::string ioctl_error;
  if (!AddFileWhitelistByIoctl(target_item_mut->file_path, target_item_mut->file_hash,
                               ioctl_error)) {
    AppendAutoSubmitFailure(summary, base_entry, ioctl_error);
    return;
  }

  target_item_mut->kernel_submitted = true;
  PersistAuditFileItemsForAutoSubmit(db, audit, "自动提交文件导出申请失败");
  summary.success_entries.push_back(base_entry);
}

bool AutoSubmitApplyTargetImpl(Database& db, api_client::Client& api, const std::string& token,
                               const std::string& current_user, const ApplyAutoSubmitTarget& target,
                               AutoSubmitSummary& summary) {
  if (target.apply_type != 1 && target.apply_type != 2) {
    return false;
  }

  if (target.apply_code.empty()) {
    AutoSubmitResultEntry entry;
    entry.apply_type_label = target.apply_type == 1 ? "应用白名单" : "文件导出";
    entry.apply_code = "-";
    if (target.apply_type != 1) {
      entry.file_code = target.file_code.empty() ? "-" : target.file_code;
    }
    entry.name = "-";
    entry.path = "-";
    entry.apply_time = target.apply_time.empty() ? "-" : target.apply_time;
    AppendAutoSubmitFailure(summary, entry, "缺少 applyCode");
    return true;
  }

  std::string instance_gate_error;
  MessageAutoSubmitInstanceGateResult instance_gate_result =
      ResolveRunningInstanceForMessageAutoSubmit(db, api, token, current_user, target,
                                                 instance_gate_error);
  if (instance_gate_result == MessageAutoSubmitInstanceGateResult::kSkip) {
    return false;
  }
  if (instance_gate_result == MessageAutoSubmitInstanceGateResult::kError) {
    AutoSubmitResultEntry entry;
    entry.apply_type_label = target.apply_type == 1 ? "应用白名单" : "文件导出";
    entry.apply_code = target.apply_code;
    if (target.apply_type != 1) {
      entry.file_code = target.file_code.empty() ? "-" : target.file_code;
    }
    entry.name = "-";
    entry.path = "-";
    entry.apply_time = target.apply_time.empty() ? "-" : target.apply_time;
    AppendAutoSubmitFailure(summary, entry, instance_gate_error);
    return true;
  }

  DomainInstance instance;
  DomainInstance* instance_ptr = nullptr;
  std::string instance_error;
  if (!EnsureInstanceForAutoSubmit(db, api, token, current_user, target, target.apply_type == 1,
                                   instance, instance_error)) {
    if (target.apply_type == 1) {
      auto local_audit = db.GetAuditByApplyCode(target.apply_code);
      Audit audit = local_audit ? *local_audit : Audit();
      audit.apply_code = target.apply_code;
      audit.apply_type = target.apply_type;
      if (audit.apply_time.empty()) {
        audit.apply_time = target.apply_time;
      }
      AutoSubmitResultEntry entry = BuildWhitelistAutoSubmitEntry(audit);
      AppendAutoSubmitFailure(summary, entry, instance_error);
      return true;
    }
    instance = {};
    instance.instance_code = target.instance_code;
    instance.domain_code = target.domain_code;
    instance_ptr = &instance;
  } else {
    instance_ptr = &instance;
  }

  Domain domain;
  Domain* domain_ptr = nullptr;
  std::string domain_code = !target.domain_code.empty()
                                ? target.domain_code
                                : (instance_ptr ? instance_ptr->domain_code : "");
  std::string domain_error;
  if (EnsureDomainForAutoSubmit(db, api, token, domain_code, domain, domain_error)) {
    domain_ptr = &domain;
  }

  Audit audit;
  std::string audit_error;
  DomainInstance audit_instance = instance_ptr ? *instance_ptr : DomainInstance();
  if (!RefreshAuditForAutoSubmit(db, api, token, current_user, audit_instance, target, audit,
                                 audit_error)) {
    AutoSubmitResultEntry entry;
    entry.apply_type_label = target.apply_type == 1 ? "应用白名单" : "文件导出";
    entry.apply_code = target.apply_code;
    if (target.apply_type != 1) {
      entry.file_code = target.file_code.empty() ? "-" : target.file_code;
    }
    entry.name = "-";
    entry.path = "-";
    entry.apply_time = target.apply_time.empty() ? "-" : target.apply_time;
    AppendAutoSubmitFailure(summary, entry, audit_error);
    return true;
  }

  if (!domain_ptr) {
    AutoSubmitResultEntry entry =
        target.apply_type == 1 ? BuildWhitelistAutoSubmitEntry(audit)
                               : BuildExportAutoSubmitEntry(
                                     audit, FindAuditFileItemByCode(audit, target.file_code)
                                                ? *FindAuditFileItemByCode(audit, target.file_code)
                                                : FileItem());
    AppendAutoSubmitFailure(summary, entry, domain_error);
    return true;
  }

  if (target.apply_type == 1) {
    AutoSubmitWhitelistAuditForTarget(db, instance_ptr, domain_ptr, audit, summary);
  } else {
    AutoSubmitExportAuditForTarget(db, domain_ptr, target.file_code, audit, summary);
  }

  return true;
}

struct RemoveWhitelistBackendTarget {
  bool ok = false;
  std::string apply_code;
  std::string file_code;
  std::string error;
};

RemoveWhitelistBackendTarget ResolveRemoveWhitelistBackendTarget(
    Database& db, const DomainInstance& instance,
    const api_client::Client::ApplyFile& removed_file) {
  RemoveWhitelistBackendTarget result;

  auto audits = db.GetAudits(instance.instance_code, 1);
  for (const auto& audit : audits) {
    if (audit.status != "已授权" || audit.file_items.empty()) {
      continue;
    }

    const FileItem* main_item = GetWhitelistAuditMainItem(audit);
    if (!main_item) {
      continue;
    }
    bool matched = false;
    if (!removed_file.file_code.empty()) {
      matched = (main_item->file_code == removed_file.file_code);
    } else {
      matched = (main_item->file_path == removed_file.file_path &&
                 main_item->file_hash == removed_file.file_hash);
    }
    if (!matched) {
      continue;
    }

    if (audit.apply_code.empty()) {
      result.error = "匹配到的应用白名单申请缺少 applyCode: " + removed_file.file_path;
      return result;
    }
    if (main_item->file_code.empty()) {
      result.error = "匹配到的应用白名单申请缺少 fileCode: " + removed_file.file_path;
      return result;
    }

    result.ok = true;
    result.apply_code = audit.apply_code;
    result.file_code = main_item->file_code;
    return result;
  }

  if (!removed_file.file_code.empty()) {
    result.error = "未找到已授权的应用白名单申请记录(fileCode=" + removed_file.file_code + ")";
  } else {
    result.error = "未找到已授权的应用白名单申请记录: " + removed_file.file_path;
  }
  return result;
}

void UpdateWhitelistFromAcl(DomainInstance& instance,
                            const std::vector<api_client::Client::ApplyFile>& files) {
  instance.whitelist.clear();
  for (const auto& f : files) {
    if (!f.file_path.empty()) {
      instance.whitelist.push_back(f.file_path);
    }
  }
}

std::string BuildSimpleJsonObject(const std::map<std::string, std::string>& kv) {
  std::stringstream ss;
  ss << "{";
  bool first = true;
  for (const auto& item : kv) {
    if (!first) {
      ss << ",";
    }
    first = false;
    ss << "\"" << json_helper::EscapeJsonString(item.first) << "\":"
       << "\"" << json_helper::EscapeJsonString(item.second) << "\"";
  }
  ss << "}";
  return ss.str();
}

int ParseTrammelDomainId(const std::string& extra) {
  if (extra.empty()) {
    return 0;
  }
  auto obj = json_helper::ParseJsonObject(extra);
  auto it = obj.find(k_trammel_domain_id_key);
  if (it == obj.end() || it->second.empty()) {
    return 0;
  }
  int domain_id = 0;
  return utils::TryParseInt(it->second, &domain_id) ? domain_id : 0;
}

std::string WithTrammelDomainId(const std::string& extra, int domain_id) {
  std::map<std::string, std::string> obj;
  if (!extra.empty()) {
    obj = json_helper::ParseJsonObject(extra);
  }
  obj[k_trammel_domain_id_key] = std::to_string(domain_id);
  return BuildSimpleJsonObject(obj);
}

std::string WithForwardedSkey(const std::string& extra, const std::string& forwarded_skey) {
  std::map<std::string, std::string> obj;
  if (!extra.empty()) {
    obj = json_helper::ParseJsonObject(extra);
  }
  obj[k_forwarded_skey_key] = forwarded_skey;
  return BuildSimpleJsonObject(obj);
}

bool ResolveDomainCreatorAuthUserId(const Domain& domain, std::string& auth_user_id,
                                    std::string& error) {
  auth_user_id.clear();
  error.clear();

  if (domain.creator.empty()) {
    error = "安全域创建者为空";
    return false;
  }
  if (domain.domain_code.empty()) {
    error = "安全域缺少domainCode";
    return false;
  }

  auth_user_id = domain.creator + domain.domain_code;
  return true;
}

bool LooksLikeOpenBaoCiphertext(const std::string& value) { return value.rfind("vault:", 0) == 0; }

bool ResolveStoredDomainPrivateKeyHex(api_client::Client& api, const std::string& token,
                                      const Domain& domain, std::string& private_key_hex,
                                      std::string& error) {
  private_key_hex.clear();
  error.clear();

  if (domain.private_key.empty()) {
    error = "privateKey为空";
    return false;
  }
  if (!LooksLikeOpenBaoCiphertext(domain.private_key)) {
    error = "本地缓存中的安全域私钥不是 OpenBao 密文，不兼容旧版明文数据";
    return false;
  }
  if (!api.OpenBaoDecryptText(token, domain.private_key, private_key_hex, error)) {
    if (error.empty()) {
      error = "调用 OpenBao 解密安全域私钥失败";
    }
    return false;
  }
  if (private_key_hex.empty()) {
    error = "解密后的安全域私钥为空";
    return false;
  }
  return true;
}

bool EnsureDomainCreatorForForwardedSkey(Database& db, api_client::Client& api,
                                         const std::string& token, const std::string& current_user,
                                         Domain* domain, std::string& error) {
  error.clear();
  (void)current_user;

  if (!domain) {
    error = "无法获取安全域详情";
    return false;
  }
  if (!domain->creator.empty()) {
    return true;
  }
  if (!api.Enabled()) {
    error = "后端接口未启用，无法回填安全域创建者";
    return false;
  }
  if (token.empty()) {
    error = "未获取到token，无法回填安全域创建者";
    return false;
  }
  if (domain->domain_code.empty()) {
    error = "安全域缺少domainCode";
    return false;
  }

  auto detail_result = api.DetailDomainInfo(token, domain->domain_code);
  if (!detail_result.ok) {
    error = "调用 /api/domain/detail 失败";
    if (!detail_result.error.empty()) {
      error += ": " + detail_result.error;
    }
    return false;
  }
  if (detail_result.auth_user_id.empty()) {
    error = "调用 /api/domain/detail 成功，但安全域创建者仍为空";
    return false;
  }

  domain->creator = detail_result.auth_user_id;
  domain->updated_at = utils::GetCurrentTimestamp();
  if (!db.UpsertDomainCache(*domain)) {
    error = "已获取安全域创建者，但写入本地缓存失败";
    return false;
  }
  return true;
}

bool DecryptForwardedSkeyToPrivateKeyHex(const std::string& forwarded_skey,
                                         const std::string& auth_user_id,
                                         std::string& private_key_hex, std::string& error) {
  private_key_hex.clear();
  error.clear();

  std::string decrypted_private_key;
  if (!encrypt_utils::DecryptTextForAuthUserId(forwarded_skey, auth_user_id, decrypted_private_key,
                                               error)) {
    return false;
  }

  try {
    ycrypto::bytes decrypted_private_key_bytes(decrypted_private_key.data(),
                                               decrypted_private_key.size());
    auto decrypted_private_key_hex = decrypted_private_key_bytes.as<ycrypto::hex_bytes>();
    private_key_hex.assign(reinterpret_cast<const char*>(decrypted_private_key_hex.data()),
                           decrypted_private_key_hex.size());
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }

  if (private_key_hex.empty()) {
    error = "解析后的私钥为空";
    return false;
  }
  return true;
}

instance_commands::internal::DeleteFormatHooks& DeleteFormatHooksState() {
  static instance_commands::internal::DeleteFormatHooks hooks;
  return hooks;
}

instance_commands::internal::StartHooks& StartHooksState() {
  static instance_commands::internal::StartHooks hooks;
  return hooks;
}

instance_commands::internal::SubmitHooks& SubmitHooksState() {
  static instance_commands::internal::SubmitHooks hooks;
  return hooks;
}

instance_commands::internal::CreateDiskHooks& CreateDiskHooksState() {
  static instance_commands::internal::CreateDiskHooks hooks;
  return hooks;
}

bool IsBlockDevicePath(const std::string& path, std::string& error) {
  error.clear();
  if (path.empty()) {
    error = "设备路径为空";
    return false;
  }

  struct stat st {};
  if (stat(path.c_str(), &st) != 0) {
    error = "访问设备路径失败: " + path + ": " + std::string(std::strerror(errno));
    return false;
  }
  if (!S_ISBLK(st.st_mode)) {
    error = "设备路径不是块设备: " + path;
    return false;
  }
  return true;
}

bool ResolveCreateDiskTargetDefault(const std::string& disk,
                                    instance_commands::internal::CreateDiskTarget& target,
                                    std::string& error) {
  error.clear();
  target = {};

  if (disk.empty()) {
    error = "设备路径为空";
    return false;
  }
  if (!utils::ResolveRealPath(disk, target.device_path)) {
    error = "无法解析设备路径: " + disk;
    return false;
  }
  if (!IsBlockDevicePath(target.device_path, error)) {
    return false;
  }

  std::string mount_point;
  if (utils::FindMountPointForDevice(target.device_path, mount_point)) {
    error = "设备已挂载，请先卸载。设备: " + target.device_path + "，挂载点: " + mount_point;
    return false;
  }
  if (utils::DeviceHasHolders(target.device_path)) {
    error = "设备已被其他设备映射占用（可能已被 LUKS 打开），请先关闭。设备: " + target.device_path;
    return false;
  }

  if (!utils::GetBlockDeviceVolumeInfo(target.device_path, target.volume_id,
                                       target.volume_size_bytes)) {
    error = "无法读取设备容量信息: " + target.device_path;
    return false;
  }
  // volume_id 允许为空：空白盘会在首次启动时初始化为 LUKS 加密盘并补记 UUID。
  return true;
}

bool ResolveCreateDiskTarget(const std::string& disk,
                             instance_commands::internal::CreateDiskTarget& target,
                             std::string& error) {
  const auto& hooks = CreateDiskHooksState();
  if (hooks.resolve_create_disk_target) {
    return hooks.resolve_create_disk_target(disk, target, error);
  }
  return ResolveCreateDiskTargetDefault(disk, target, error);
}

bool ResolveStandaloneDiskPartitionTargetDefault(
    const std::string& instance_disk_path, instance_commands::internal::DeleteFormatTarget& target,
    std::string& error) {
  error.clear();
  target = {};

  if (instance_disk_path.empty()) {
    error = "实例磁盘路径为空";
    return false;
  }

  // New records store the partition block-device path; the device may or may not be mounted.
  std::string resolved_device;
  if (utils::ResolveRealPath(instance_disk_path, resolved_device) &&
      utils::IsBlockDevice(resolved_device)) {
    target.resolved_path = resolved_device;
    target.mount_source = resolved_device;
    target.device_path = resolved_device;
    (void)utils::FindMountPointForDevice(resolved_device, target.mount_point);
    return true;
  }

  // Legacy records store the mount point of the partition.
  if (!utils::ResolveMountInfoForPath(instance_disk_path, target.resolved_path, target.mount_point,
                                      target.mount_source)) {
    error = "解析实例磁盘路径挂载信息失败: " + instance_disk_path;
    return false;
  }
  if (target.resolved_path != target.mount_point) {
    error = "实例路径不是独立磁盘分区挂载点。实例路径: " + instance_disk_path +
            "，实际挂载点: " + target.mount_point;
    return false;
  }
  if (!utils::BuildDevicePathFromMountSource(target.mount_source, target.device_path)) {
    error = "挂载源不是块设备: " + target.mount_source;
    return false;
  }
  if (!IsBlockDevicePath(target.device_path, error)) {
    return false;
  }
  return true;
}

bool ResolveStandaloneDiskPartitionTarget(const std::string& instance_disk_path,
                                          instance_commands::internal::DeleteFormatTarget& target,
                                          std::string& error) {
  const auto& hooks = DeleteFormatHooksState();
  if (hooks.resolve_format_target) {
    return hooks.resolve_format_target(instance_disk_path, target, error);
  }
  return ResolveStandaloneDiskPartitionTargetDefault(instance_disk_path, target, error);
}

bool IsPathWithinInstanceRoot(const std::string& instance_root_real_path,
                              const std::string& file_real_path) {
  if (instance_root_real_path.empty() || file_real_path.empty()) {
    return false;
  }
  if (instance_root_real_path == "/") {
    return !file_real_path.empty() && file_real_path[0] == '/';
  }
  if (file_real_path == instance_root_real_path) {
    return true;
  }
  return file_real_path.size() > instance_root_real_path.size() &&
         file_real_path.compare(0, instance_root_real_path.size(), instance_root_real_path) == 0 &&
         file_real_path[instance_root_real_path.size()] == '/';
}

struct ExportPathOwnershipCheckResult {
  bool ok = false;
  std::string instance_root_real_path;
  std::vector<std::string> invalid_paths;
  std::string error;
};

ExportPathOwnershipCheckResult CollectPathsOutsideInstanceRoot(
    const std::string& instance_root_path, const std::vector<std::string>& file_paths) {
  ExportPathOwnershipCheckResult result;
  if (!utils::ResolveRealPath(instance_root_path, result.instance_root_real_path)) {
    result.error = "解析安全域实例路径失败: " + instance_root_path;
    return result;
  }

  // Paths that cannot be resolved yet continue through the existing existence/hash checks so the
  // command keeps its current error semantics for missing files.
  for (const auto& path : file_paths) {
    std::string file_real_path;
    if (!utils::ResolveRealPath(path, file_real_path)) {
      continue;
    }
    if (!IsPathWithinInstanceRoot(result.instance_root_real_path, file_real_path)) {
      result.invalid_paths.push_back(path);
    }
  }

  result.ok = true;
  return result;
}

struct CommandCaptureResult {
  bool ok = false;
  int exit_code = -1;
  std::string output;
  std::string error;
};

CommandCaptureResult RunCommandCaptureOutput(const std::vector<std::string>& argv) {
  CommandCaptureResult result;
  if (argv.empty() || argv.front().empty()) {
    result.error = "命令路径为空";
    return result;
  }
  if (!utils::FileExists(argv.front())) {
    result.error = "未找到命令: " + argv.front();
    return result;
  }

  int pipefd[2] = {-1, -1};
  if (pipe(pipefd) != 0) {
    result.error = "创建管道失败: " + std::string(std::strerror(errno));
    return result;
  }

  pid_t pid = fork();
  if (pid < 0) {
    const int saved_errno = errno;
    close(pipefd[0]);
    close(pipefd[1]);
    result.error = "创建子进程失败: " + std::string(std::strerror(saved_errno));
    return result;
  }

  if (pid == 0) {
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[0]);
    close(pipefd[1]);

    std::vector<char*> exec_argv;
    exec_argv.reserve(argv.size() + 1);
    for (const auto& arg : argv) {
      exec_argv.push_back(const_cast<char*>(arg.c_str()));
    }
    exec_argv.push_back(nullptr);

    execv(argv.front().c_str(), exec_argv.data());
    _exit(127);
  }

  close(pipefd[1]);
  char buffer[4096];
  while (true) {
    const ssize_t count = read(pipefd[0], buffer, sizeof(buffer));
    if (count > 0) {
      result.output.append(buffer, static_cast<size_t>(count));
      continue;
    }
    if (count == 0) {
      break;
    }
    if (errno == EINTR) {
      continue;
    }

    const int saved_errno = errno;
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    result.error = "读取命令输出失败: " + std::string(std::strerror(saved_errno));
    return result;
  }
  close(pipefd[0]);

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      result.error = "等待命令结束失败: " + std::string(std::strerror(errno));
      return result;
    }
  }

  if (!WIFEXITED(status)) {
    result.error = "命令异常退出";
    return result;
  }

  result.ok = true;
  result.exit_code = WEXITSTATUS(status);
  return result;
}

// Instance partitions are LUKS containers keyed by the domain private key; LUKS operations go
// through libcryptsetup in-process, so the key stays in memory and never reaches a child process
// or the command line. The key is passed as raw bytes (no trailing newline), matching the byte
// semantics of the previous `cryptsetup --key-file -` invocation, so disks formatted by older
// versions keep unlocking.
struct CryptDeviceDeleter {
  void operator()(struct crypt_device* cd) const { crypt_free(cd); }
};
using CryptDevicePtr = std::unique_ptr<struct crypt_device, CryptDeviceDeleter>;

void CollectCryptErrorLog(int level, const char* msg, void* usrptr) {
  if (level != CRYPT_LOG_ERROR || msg == nullptr || usrptr == nullptr) {
    return;
  }
  auto* sink = static_cast<std::string*>(usrptr);
  std::string line(msg);
  while (!line.empty() && line.back() == '\n') {
    line.pop_back();
  }
  if (line.empty()) {
    return;
  }
  if (!sink->empty()) {
    sink->append("; ");
  }
  sink->append(line);
}

std::string DescribeCryptFailure(const std::string& operation, int code, const std::string& log) {
  std::string message = operation + " 失败，返回码 " + std::to_string(code);
  if (code < 0) {
    message += " (" + std::string(std::strerror(-code)) + ")";
  }
  if (!log.empty()) {
    message += "，输出: " + log;
  }
  return message;
}

std::string LuksMapperNameForInstance(const std::string& instance_code) {
  return "dv-" + instance_code;
}

std::string LuksMapperPathForInstance(const std::string& instance_code) {
  return "/dev/mapper/" + LuksMapperNameForInstance(instance_code);
}

bool IsLuksDevice(const std::string& device_path) {
  struct crypt_device* raw = nullptr;
  if (crypt_init(&raw, device_path.c_str()) < 0) {
    return false;
  }
  CryptDevicePtr device(raw);
  return crypt_load(device.get(), CRYPT_LUKS, nullptr) == 0;
}

bool LuksFormatDevice(const std::string& device_path, const std::string& passphrase,
                      std::string& error) {
  error.clear();
  struct crypt_device* raw = nullptr;
  int code = crypt_init(&raw, device_path.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("打开设备 " + device_path, code, "");
    return false;
  }
  CryptDevicePtr device(raw);
  std::string crypt_log;
  crypt_set_log_callback(device.get(), CollectCryptErrorLog, &crypt_log);
  // Same defaults as `cryptsetup luksFormat` 2.x: LUKS2, aes-xts-plain64, 512-bit volume key.
  code =
      crypt_format(device.get(), CRYPT_LUKS2, "aes", "xts-plain64", nullptr, nullptr, 64, nullptr);
  if (code < 0) {
    error = DescribeCryptFailure("LUKS 格式化", code, crypt_log);
    return false;
  }
  code = crypt_keyslot_add_by_volume_key(device.get(), CRYPT_ANY_SLOT, nullptr, 0,
                                         passphrase.data(), passphrase.size());
  if (code < 0) {
    error = DescribeCryptFailure("写入 LUKS 密钥槽", code, crypt_log);
    return false;
  }
  return true;
}

bool LuksOpenDevice(const std::string& device_path, const std::string& mapper_name,
                    const std::string& passphrase, std::string& error) {
  error.clear();
  struct crypt_device* raw = nullptr;
  int code = crypt_init(&raw, device_path.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("打开设备 " + device_path, code, "");
    return false;
  }
  CryptDevicePtr device(raw);
  std::string crypt_log;
  crypt_set_log_callback(device.get(), CollectCryptErrorLog, &crypt_log);
  code = crypt_load(device.get(), CRYPT_LUKS, nullptr);
  if (code < 0) {
    error = DescribeCryptFailure("读取 LUKS 头", code, crypt_log);
    return false;
  }
  code = crypt_activate_by_passphrase(device.get(), mapper_name.c_str(), CRYPT_ANY_SLOT,
                                      passphrase.data(), passphrase.size(), 0);
  if (code < 0) {
    error = DescribeCryptFailure("解锁 LUKS 设备", code, crypt_log);
    return false;
  }
  return true;
}

bool LuksCloseMapping(const std::string& mapper_name, std::string& error) {
  error.clear();
  struct crypt_device* raw = nullptr;
  int code = crypt_init_by_name(&raw, mapper_name.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("查找加密映射 " + mapper_name, code, "");
    return false;
  }
  CryptDevicePtr device(raw);
  std::string crypt_log;
  crypt_set_log_callback(device.get(), CollectCryptErrorLog, &crypt_log);
  code = crypt_deactivate(device.get(), mapper_name.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("关闭加密映射", code, crypt_log);
    return false;
  }
  return true;
}

bool UnmountDeleteMountPointDefault(const std::string& mount_point, std::string& error) {
  error.clear();
  if (mount_point.empty()) {
    error = "挂载点为空";
    return false;
  }
  if (umount(mount_point.c_str()) != 0) {
    error = "卸载挂载点失败: " + mount_point + ": " + std::string(std::strerror(errno));
    return false;
  }
  return true;
}

bool UnmountDeleteMountPoint(const std::string& mount_point, std::string& error) {
  const auto& hooks = DeleteFormatHooksState();
  if (hooks.unmount_mount_point) {
    return hooks.unmount_mount_point(mount_point, error);
  }
  return UnmountDeleteMountPointDefault(mount_point, error);
}

bool FormatDeviceExt4Default(const std::string& device_path, std::string& error);

// Unlock and mount the instance partition for start. The instance record must store a
// block-device path: the device is a LUKS container keyed by the domain private key — blank
// devices are initialized (luksFormat + inner ext4) on first start — then opened as
// /dev/mapper/dv-<instance_code> and mounted at /mnt/<instance_code>. Plain (non-LUKS)
// filesystem paths are rejected: instance data is only allowed on an encrypted volume, and any
// failure to set up the LUKS container aborts the start. mounted_here/opened_here report what
// this call performed, so failure paths only roll back state they own.
bool MountInstanceDeviceDefault(const std::string& instance_disk_path,
                                const std::string& instance_code,
                                const std::string& domain_private_key_hex,
                                InstanceMountState& state, std::string& error) {
  error.clear();
  state = {};

  std::string resolved_device;
  if (!utils::ResolveRealPath(instance_disk_path, resolved_device) ||
      !utils::IsBlockDevice(resolved_device)) {
    error = "实例磁盘路径不是块设备: " + instance_disk_path +
            "。实例数据必须存放在 LUKS 加密盘上，不允许使用未加密的普通文件系统路径";
    return false;
  }

  if (instance_code.empty()) {
    error = "实例编号为空，无法确定挂载点";
    return false;
  }

  const std::string mapper_name = LuksMapperNameForInstance(instance_code);
  const std::string mapper_path = LuksMapperPathForInstance(instance_code);
  const std::string target = "/mnt/" + instance_code;

  if (utils::FileExists(mapper_path)) {
    // Mapping left over from a previous run; reuse it.
    state.mapper_name = mapper_name;
  } else {
    std::string existing_mount;
    if (utils::FindMountPointForDevice(resolved_device, existing_mount)) {
      error = "设备已挂载于其他位置，请先卸载。设备: " + resolved_device +
              "，挂载点: " + existing_mount;
      return false;
    }
    if (utils::DeviceHasHolders(resolved_device)) {
      error = "设备已被其他设备映射占用（可能已被 LUKS 打开），请先关闭。设备: " + resolved_device;
      return false;
    }
    if (domain_private_key_hex.empty()) {
      error = "缺少安全域私钥，无法解锁加密盘";
      return false;
    }

    if (!IsLuksDevice(resolved_device)) {
      std::string luks_error;
      if (!LuksFormatDevice(resolved_device, domain_private_key_hex, luks_error)) {
        error = "初始化 LUKS 加密盘失败: " + luks_error;
        return false;
      }
      state.luks_formatted = true;
    }

    std::string open_error;
    if (!LuksOpenDevice(resolved_device, mapper_name, domain_private_key_hex, open_error)) {
      error = "解锁 LUKS 加密盘失败（安全域私钥不匹配或设备异常）: " + open_error;
      return false;
    }
    state.mapper_name = mapper_name;
    state.opened_here = true;

    if (state.luks_formatted) {
      std::string mkfs_error;
      if (!FormatDeviceExt4Default(mapper_path, mkfs_error)) {
        std::string close_error;
        LuksCloseMapping(mapper_name, close_error);
        state.opened_here = false;
        error = "初始化加密盘文件系统失败: " + mkfs_error;
        return false;
      }
    }
  }

  auto fail_with_close = [&](const std::string& message) {
    if (state.opened_here) {
      std::string close_error;
      LuksCloseMapping(mapper_name, close_error);
      state.opened_here = false;
    }
    error = message;
    return false;
  };

  std::string mapper_mount;
  if (utils::FindMountPointForDevice(mapper_path, mapper_mount)) {
    if (mapper_mount == target) {
      state.mount_point = target;
      return true;
    }
    return fail_with_close("加密盘已挂载于其他位置，请先卸载。映射设备: " + mapper_path +
                           "，挂载点: " + mapper_mount);
  }

  if (mkdir(target.c_str(), 0755) != 0 && errno != EEXIST) {
    return fail_with_close("创建挂载点目录失败: " + target + ": " +
                           std::string(std::strerror(errno)));
  }
  if (mount(mapper_path.c_str(), target.c_str(), "ext4", 0, nullptr) != 0) {
    return fail_with_close("挂载加密盘失败: " + mapper_path + " -> " + target + ": " +
                           std::string(std::strerror(errno)));
  }
  state.mount_point = target;
  state.mounted_here = true;
  return true;
}

bool MountInstanceDevice(const std::string& instance_disk_path, const std::string& instance_code,
                         const std::string& domain_private_key_hex, InstanceMountState& state,
                         std::string& error) {
  const auto& hooks = StartHooksState();
  if (hooks.mount_instance_device) {
    return hooks.mount_instance_device(instance_disk_path, instance_code, domain_private_key_hex,
                                       state, error);
  }
  return MountInstanceDeviceDefault(instance_disk_path, instance_code, domain_private_key_hex,
                                    state, error);
}

bool UnmountStartMountPoint(const std::string& mount_point, std::string& error) {
  error.clear();
  if (mount_point.empty()) {
    error = "挂载点为空";
    return false;
  }
  if (umount(mount_point.c_str()) != 0) {
    error = "卸载挂载点失败: " + mount_point + ": " + std::string(std::strerror(errno));
    return false;
  }
  return true;
}

bool FormatDeviceExt4Default(const std::string& device_path, std::string& error) {
  error.clear();
  if (device_path.empty()) {
    error = "设备路径为空";
    return false;
  }

  const auto result = RunCommandCaptureOutput({"/usr/sbin/mkfs.ext4", "-F", "--", device_path});
  if (!result.ok) {
    error = result.error;
    return false;
  }
  if (result.exit_code != 0) {
    error = "调用 /usr/sbin/mkfs.ext4 失败(exitCode=" + std::to_string(result.exit_code) + ")";
    const std::string output_summary = utils::Trim(result.output);
    if (!output_summary.empty()) {
      error += ": " + output_summary;
    }
    return false;
  }
  return true;
}

bool FormatDeviceExt4(const std::string& device_path, std::string& error) {
  const auto& hooks = DeleteFormatHooksState();
  if (hooks.format_device_ext4) {
    return hooks.format_device_ext4(device_path, error);
  }
  return FormatDeviceExt4Default(device_path, error);
}

struct TrammelResult {
  bool ok = false;
  int domain_id = 0;
  std::string error;
};

struct RemoveProcWhitelistResult {
  bool ok = false;
  bool already_absent = false;
  std::string error;
};

bool ParseSha256Hex(const std::string& hash_hex, unsigned char out[TRAMMEL_HASH_LEN],
                    std::string& error) {
  error.clear();

  std::string normalized_hash = encrypt_utils::StripHexPrefix(hash_hex);
  if (normalized_hash.size() != TRAMMEL_HASH_LEN * 2) {
    error = "文件hash长度无效";
    return false;
  }

  for (size_t i = 0; i < TRAMMEL_HASH_LEN; ++i) {
    unsigned char byte = 0;
    if (!utils::TryParseHexByte(normalized_hash.substr(i * 2, 2), &byte)) {
      error = "文件hash不是有效的十六进制";
      return false;
    }
    out[i] = byte;
  }

  return true;
}

bool VerifyApproveSignatureDirect(const std::string& approve_sig_hex,
                                  const std::string& file_hash_hex,
                                  const std::string& public_key_hex, std::string& error) {
  error.clear();

  if (approve_sig_hex.empty()) {
    error = "approve_sig为空";
    return false;
  }
  if (file_hash_hex.empty()) {
    error = "file_hash为空";
    return false;
  }
  if (public_key_hex.empty()) {
    error = "public_key为空";
    return false;
  }

  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
    std::string normalized_sig = encrypt_utils::StripHexPrefix(approve_sig_hex);
    std::string normalized_file_hash = encrypt_utils::StripHexPrefix(file_hash_hex);
    std::string normalized_public_key = encrypt_utils::StripHexPrefix(public_key_hex);

    ycrypto::bytes signature_bytes =
        ycrypto::hex_bytes(normalized_sig.c_str(), normalized_sig.size()).as<ycrypto::bytes>();
    ycrypto::bytes file_hash_bytes =
        ycrypto::hex_bytes(normalized_file_hash.c_str(), normalized_file_hash.size())
            .as<ycrypto::bytes>();
    ycrypto::bytes public_key_bytes =
        ycrypto::hex_bytes(normalized_public_key.c_str(), normalized_public_key.size())
            .as<ycrypto::bytes>();

    if (signature_bytes.empty()) {
      error = "approve_sig解析结果为空";
      return false;
    }
    if (file_hash_bytes.empty()) {
      error = "file_hash解析结果为空";
      return false;
    }
    if (public_key_bytes.empty()) {
      error = "public_key解析结果为空";
      return false;
    }
    if (!ycrypto::verify_message_signature(crypto_ptr.get(), signature_bytes, file_hash_bytes,
                                           public_key_bytes)) {
      error = "签名验证不通过";
      return false;
    }
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

TrammelResult TrammelAddDomain(const std::string& path) {
  TrammelResult result;
  if (path.empty()) {
    result.error = "安全域磁盘路径为空";
    return result;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    result.error = "安全域磁盘路径过长";
    return result;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    result.error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return result;
  }

  struct trammel_ioctl_add_domain req {};
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());

  int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_DOMAIN, &req);
  int saved_errno = errno;
  close(fd);
  if (rc <= 0) {
    result.error = "调用 TRAMMEL_IOCTL_ADD_DOMAIN 失败: " + std::string(std::strerror(saved_errno));
    return result;
  }

  result.ok = true;
  result.domain_id = rc;
  return result;
}

TrammelResult TrammelRemoveDomain(int domain_id) {
  TrammelResult result;
  if (domain_id <= 0) {
    result.error = "内核域ID无效";
    return result;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    result.error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return result;
  }

  struct trammel_ioctl_remove_domain req {};
  req.domain_id = static_cast<__s32>(domain_id);
  int rc = ioctl(fd, TRAMMEL_IOCTL_REMOVE_DOMAIN, &req);
  int saved_errno = errno;
  close(fd);
  if (rc != 0 && saved_errno != ESRCH) {
    result.error =
        "调用 TRAMMEL_IOCTL_REMOVE_DOMAIN 失败: " + std::string(std::strerror(saved_errno));
    return result;
  }

  result.ok = true;
  return result;
}

TrammelResult AddStartTrammelDomain(const std::string& path) {
  const auto& hooks = StartHooksState();
  if (hooks.add_trammel_domain) {
    TrammelResult result;
    result.ok = hooks.add_trammel_domain(path, result.domain_id, result.error);
    return result;
  }
  return TrammelAddDomain(path);
}

bool RemoveStartTrammelDomain(int domain_id, std::string& error) {
  error.clear();
  const auto& hooks = StartHooksState();
  if (hooks.remove_trammel_domain) {
    return hooks.remove_trammel_domain(domain_id, error);
  }

  auto result = TrammelRemoveDomain(domain_id);
  if (!result.ok) {
    error = result.error;
    return false;
  }
  return true;
}

bool RemoveDeleteTrammelDomain(int domain_id, std::string& error) {
  error.clear();
  const auto& hooks = DeleteFormatHooksState();
  if (hooks.remove_trammel_domain) {
    return hooks.remove_trammel_domain(domain_id, error);
  }

  auto result = TrammelRemoveDomain(domain_id);
  if (!result.ok) {
    error = result.error;
    return false;
  }
  return true;
}

bool AddFileWhitelistByIoctl(const std::string& path, const std::string& hash_hex,
                             std::string& error) {
  error.clear();
  const auto& hooks = SubmitHooksState();
  if (hooks.add_file_whitelist) {
    return hooks.add_file_whitelist(path, hash_hex, error);
  }
  if (path.empty()) {
    error = "文件路径为空";
    return false;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    error = "文件路径过长";
    return false;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes, error)) {
    return false;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return false;
  }

  struct trammel_ioctl_add_whitelist req {};
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());
  std::memcpy(req.hash, hash_bytes, TRAMMEL_HASH_LEN);

  int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_WHITELIST, &req);
  int saved_errno = errno;
  close(fd);
  if (rc != 0) {
    error = "调用 TRAMMEL_IOCTL_ADD_WHITELIST 失败: " + std::string(std::strerror(saved_errno));
    return false;
  }
  return true;
}

bool AddProcWhitelistByIoctl(int domain_id, const std::string& path, const std::string& hash_hex,
                             std::string& error) {
  error.clear();
  const auto& hooks = SubmitHooksState();
  if (hooks.add_proc_whitelist) {
    return hooks.add_proc_whitelist(domain_id, path, hash_hex, error);
  }
  if (domain_id <= 0) {
    error = "内核domain_id无效";
    return false;
  }
  if (path.empty()) {
    error = "应用白名单路径为空";
    return false;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    error = "应用白名单路径过长";
    return false;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes, error)) {
    return false;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return false;
  }

  struct trammel_ioctl_add_proc_whitelist req {};
  req.domain_id = static_cast<__s32>(domain_id);
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());
  std::memcpy(req.hash, hash_bytes, TRAMMEL_HASH_LEN);

  int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_PROC_WHITELIST, &req);
  int saved_errno = errno;
  close(fd);
  if (rc != 0) {
    error =
        "调用 TRAMMEL_IOCTL_ADD_PROC_WHITELIST 失败: " + std::string(std::strerror(saved_errno));
    return false;
  }
  return true;
}

RemoveProcWhitelistResult RemoveProcWhitelistByIoctl(int domain_id, const std::string& path,
                                                     const std::string& hash_hex) {
  RemoveProcWhitelistResult result;
  if (domain_id <= 0) {
    result.error = "内核domain_id无效";
    return result;
  }
  if (path.empty()) {
    result.error = "应用白名单路径为空";
    return result;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    result.error = "应用白名单路径过长";
    return result;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes, result.error)) {
    return result;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    result.error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return result;
  }

  struct trammel_ioctl_remove_proc_whitelist req {};
  req.domain_id = static_cast<__s32>(domain_id);
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());
  std::memcpy(req.hash, hash_bytes, TRAMMEL_HASH_LEN);

  int rc = ioctl(fd, TRAMMEL_IOCTL_REMOVE_PROC_WHITELIST, &req);
  int saved_errno = errno;
  close(fd);
  if (rc != 0) {
    if (saved_errno == EIO) {
      result.ok = true;
      result.already_absent = true;
      return result;
    }
    result.error =
        "调用 TRAMMEL_IOCTL_REMOVE_PROC_WHITELIST 失败: " + std::string(std::strerror(saved_errno));
    return result;
  }

  result.ok = true;
  return result;
}

std::unique_ptr<Domain> ResolveDomain(Database& db, const std::string& identifier, int& rc) {
  rc = 0;
  std::string error;
  auto domain = db.FindDomainByIdentifier(identifier, &error);
  if (domain) {
    return domain;
  }

  if (!error.empty()) {
    output::PrintError(error);
    rc = 7;
  } else {
    output::PrintError("未找到安全域: " + identifier);
    rc = 5;
  }
  return nullptr;
}

std::unique_ptr<DomainInstance> ResolveInstance(Database& db, const std::string& identifier,
                                                int& rc) {
  rc = 0;
  std::string error;
  auto instance = db.GetDomainInstance(identifier, &error);
  if (instance) {
    return instance;
  }

  if (!error.empty()) {
    output::PrintError(error);
    rc = 7;
  } else {
    output::PrintError("未找到安全域实例: " + identifier);
    rc = 5;
  }
  return nullptr;
}

bool IsInstanceMissingOnBackend(const api_client::Client::InstanceDetailResult& detail_result) {
  return !detail_result.ok && detail_result.result_code == 400 &&
         detail_result.result_desc.find("实例不存在") != std::string::npos;
}

void DeleteStaleLocalInstance(Database& db, const DomainInstance& instance) {
  if (!db.DeleteInstanceByCode(instance.instance_code)) {
    const std::string message = "删除本地不存在的实例缓存失败: " +
                                (instance.instance_code.empty() ? "未知" : instance.instance_code);
    std::cerr << message << std::endl;
    sentry_client::CaptureWarning(message);
  }
}

void ApplyInstanceDetailToLocalInstance(
    const api_client::Client::InstanceDetailResult& detail_result, DomainInstance& instance) {
  if (!detail_result.instance.domain_code.empty()) {
    instance.domain_code = detail_result.instance.domain_code;
  }
  if (!detail_result.instance.instance_name.empty()) {
    instance.name = detail_result.instance.instance_name;
  }

  std::string refreshed_status = InstanceStatusFromBackend(detail_result.instance.instance_status);
  if (!refreshed_status.empty()) {
    instance.status = refreshed_status;
  }
  if (!detail_result.instance.auth_user_id.empty()) {
    instance.creator = detail_result.instance.auth_user_id;
  }
  if (!detail_result.instance.create_time.empty()) {
    instance.created_at = detail_result.instance.create_time;
  }
  if (detail_result.instance.volume_size > 0) {
    instance.volume_size = detail_result.instance.volume_size;
  }
  if (!detail_result.extra.empty() && !IsNullLiteral(detail_result.extra)) {
    instance.extra = detail_result.extra;
  }
}

bool RefreshLocalInstanceForList(Database& db, api_client::Client& api, const std::string& token,
                                 DomainInstance& instance, bool& removed) {
  removed = false;
  if (instance.instance_code.empty()) {
    return true;
  }

  auto detail_result = api.DetailDomainInstance(token, instance.instance_code);
  if (!detail_result.ok) {
    if (IsInstanceMissingOnBackend(detail_result)) {
      DeleteStaleLocalInstance(db, instance);
      removed = true;
      return true;
    }

    std::string warning =
        "调用 /api/instance/detail 失败，使用本地实例缓存: " + instance.instance_code;
    if (!detail_result.error.empty()) {
      warning += ": " + detail_result.error;
    }
    output::PrintWarning(warning);
    return true;
  }

  ApplyInstanceDetailToLocalInstance(detail_result, instance);

  DomainInstance refreshed = instance;
  if (!db.SaveDomainInstance(refreshed)) {
    output::PrintWarning("更新本地实例缓存失败，使用刷新后的内存数据继续展示: " +
                         instance.instance_code);
  }
  return true;
}

std::string ResolveDeleteEffectiveStatus(Database& db, api_client::Client& api,
                                         const std::string& token, DomainInstance& instance) {
  if (!api.Enabled() || token.empty() || instance.instance_code.empty()) {
    return instance.status;
  }

  auto detail_result = api.DetailDomainInstance(token, instance.instance_code);
  if (!detail_result.ok) {
    std::string warning =
        "调用 /api/instance/detail 失败，使用本地实例缓存: " + instance.instance_code;
    if (!detail_result.error.empty()) {
      warning += ": " + detail_result.error;
    }
    output::PrintWarning(warning);
    return instance.status;
  }

  ApplyInstanceDetailToLocalInstance(detail_result, instance);

  DomainInstance refreshed = instance;
  if (!db.SaveDomainInstance(refreshed)) {
    output::PrintWarning("更新本地实例缓存失败，使用刷新后的内存状态继续删除: " +
                         instance.instance_code);
  }
  return instance.status;
}
}  // namespace

namespace instance_commands {

namespace internal {

void SetDeleteFormatHooksForTest(const DeleteFormatHooks& hooks) {
  DeleteFormatHooksState() = hooks;
}

void ResetDeleteFormatHooksForTest() { DeleteFormatHooksState() = {}; }

void SetStartHooksForTest(const StartHooks& hooks) { StartHooksState() = hooks; }

void ResetStartHooksForTest() { StartHooksState() = {}; }

void SetCreateDiskHooksForTest(const CreateDiskHooks& hooks) { CreateDiskHooksState() = hooks; }

void ResetCreateDiskHooksForTest() { CreateDiskHooksState() = {}; }

void SetSubmitHooksForTest(const SubmitHooks& hooks) { SubmitHooksState() = hooks; }

void ResetSubmitHooksForTest() { SubmitHooksState() = {}; }

void PrintAutoSubmitSummary(const AutoSubmitSummary& summary) { ::PrintAutoSubmitSummary(summary); }

bool AutoSubmitApplyTarget(Database& db, api_client::Client& api, const std::string& token,
                           const std::string& current_user, const ApplyAutoSubmitTarget& target,
                           AutoSubmitSummary& summary) {
  return AutoSubmitApplyTargetImpl(db, api, token, current_user, target, summary);
}

}  // namespace internal

int Execute(const std::string& action, const CommandOptions& options) {
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  if (options.help) {
    PrintActionHelp(action);
    return 0;
  }

  int login_rc = cli_support::RequireLoggedIn();
  if (login_rc != 0) {
    return login_rc;
  }

  return cli_support::DispatchAction(action, options, kActions, PrintHelp);
}

int Create(const CommandOptions& options) {
  std::string domain_id = options.GetOption("d", options.GetOption("domain"));
  std::string name = options.GetOption("n", options.GetOption("name"));
  std::string disk = options.GetOption("disk");
  std::string whitelist = options.GetOption("whitelist", "");

  if (domain_id.empty()) {
    output::PrintError("请提供所属安全域 (-d 或 --domain)");
    return 2;
  }
  if (name.empty()) {
    output::PrintError("请提供实例名称 (-n 或 --name)");
    return 2;
  }
  if (disk.empty()) {
    output::PrintError("请提供磁盘分区路径 (--disk)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, domain_id, rc);
  if (!domain) {
    return rc;
  }

  auto domain_detail = db.GetDomain(domain->domain_code);
  if (!domain_detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  if (domain_detail->status != "运行中") {
    output::PrintError("安全域 \"" + domain_detail->name + "\" 不在运行状态，无法创建实例");
    return 7;
  }

  internal::CreateDiskTarget disk_target;
  std::string disk_target_error;
  if (!ResolveCreateDiskTarget(disk, disk_target, disk_target_error)) {
    output::PrintError("创建安全域实例失败：--disk 必须是未挂载的磁盘分区块设备路径。原因: " +
                       disk_target_error);
    return 2;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  std::string created_at = utils::GetCurrentTimestamp();
  const std::string& volume_id = disk_target.volume_id;
  const long long volume_size_bytes = disk_target.volume_size_bytes;
  bool volume_check_ok = volume_id.empty();
  if (!volume_id.empty() && db.IsVolumeIdUsed(volume_id, &volume_check_ok)) {
    std::string occupied_instance_code = db.GetInstanceCodeByVolumeId(volume_id);
    std::string occupied_disk = db.GetDiskPartitionByVolumeId(volume_id);
    if (occupied_instance_code.empty()) {
      occupied_instance_code = "未知";
    }
    if (occupied_disk.empty()) {
      occupied_disk = disk_target.device_path;
    }
    output::PrintError("设备已被安全域实例 \"" + occupied_instance_code +
                       "\" 占用，无法创建安全域实例。设备UUID: \"" + volume_id +
                       "\"，设备路径: \"" + occupied_disk + "\"");
    return 2;
  }
  if (!volume_check_ok) {
    output::PrintError("无法校验设备是否被占用，请稍后重试。");
    return 1;
  }

  // Create instance detail
  DomainInstance instance;
  instance.domain_code = domain_detail->domain_code;
  instance.status = "待审核";
  instance.name = name;
  instance.creator = current_user;
  instance.disk_partition = disk_target.device_path;
  instance.created_at = created_at;
  instance.volume_id = volume_id;
  instance.volume_size = volume_size_bytes;

  std::vector<api_client::Client::ApplyFile> apply_files;
  std::vector<api_client::Client::ApplyFile> local_acl_files;
  if (!whitelist.empty()) {
    auto whitelist_paths = utils::Split(whitelist, ',');
    if (whitelist_paths.size() != 1) {
      output::PrintError("创建实例时 --whitelist 仅支持单个应用程序路径");
      return 2;
    }

    std::string normalized_path = utils::NormalizePath(whitelist_paths.front());
    api_client::Client::ApplyFile main_acl_file;
    std::string apply_file_error;
    if (!internal::BuildApplyFileFromPath(normalized_path, main_acl_file, apply_file_error)) {
      output::PrintError(apply_file_error);
      return 2;
    }

    auto apply_files_result = internal::BuildWhitelistApplyFiles(normalized_path, main_acl_file);
    if (!apply_files_result.ok) {
      output::PrintError("构建应用白名单申请文件列表失败: " + apply_files_result.error);
      return 1;
    }
    if (!apply_files_result.skipped_virtual_deps.empty()) {
      output::PrintWarning("已跳过无真实路径的动态依赖项: " +
                           utils::Join(apply_files_result.skipped_virtual_deps, ", "));
    }

    apply_files = apply_files_result.files;
    main_acl_file.is_master = 1;
    local_acl_files.push_back(main_acl_file);
  }

  instance.acl = BuildAclJson(local_acl_files);
  UpdateWhitelistFromAcl(instance, local_acl_files);

  std::string token;
  auto current_user_info = db.GetUserByAuthUserId(current_user);
  if (current_user_info) {
    token = current_user_info->token;
  }
  std::string domain_code =
      domain_detail->domain_code.empty() ? domain->domain_code : domain_detail->domain_code;

  // Direct API call to /api/instance/create
  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法创建安全域实例");
    return 1;
  }
  if (token.empty()) {
    output::PrintError("未获取到token，无法调用 /api/instance/create");
    return 1;
  }
  if (domain_code.empty()) {
    output::PrintError("domainCode为空，无法调用 /api/instance/create");
    return 1;
  }

  auto create_result = api.CreateDomainInstance(instance, apply_files, token, domain_code);
  if (!create_result.ok) {
    if (PrintAccountArrearsBlock(create_result.backend_result)) {
      return 1;
    }
    output::PrintError("调用后端接口失败: 创建安全域实例");
    return 1;
  }
  if (create_result.instance_code.empty()) {
    output::PrintError("后端未返回instanceCode，无法写入本地实例");
    return 1;
  }
  instance.instance_code = create_result.instance_code;

  if (!apply_files.empty()) {
    if (create_result.file_list.size() != apply_files.size()) {
      output::PrintError("后端返回的fileList数量与申请文件数量不一致");
      return 1;
    }
    for (size_t i = 0; i < apply_files.size(); ++i) {
      apply_files[i].file_code = create_result.file_list[i].file_code;
    }
    if (!local_acl_files.empty()) {
      local_acl_files.front().file_code = apply_files.front().file_code;
    }
    instance.acl = BuildAclJson(local_acl_files);
    UpdateWhitelistFromAcl(instance, local_acl_files);
  }

  if (!db.SaveDomainInstance(instance)) {
    output::PrintError("创建安全域实例失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域实例创建成功！实例需等待安全域创建者审核。");

  std::vector<std::pair<std::string, std::string>> items = {
      {"实例编号", instance.instance_code},
      {"实例名称", name},
      {"所属安全域", domain_detail->name},
      {"状态", "待审核"},
      {"创建者", ResolveDisplayName(db, current_user)},
      {"磁盘分区", disk_target.device_path},
      {"申请时间", created_at}};
  output::PrintDetailBox("实例详情", items);

  if (!apply_files.empty()) {
    std::cout << std::endl << "应用白名单申请文件列表:" << std::endl;
    for (size_t i = 0; i < apply_files.size(); ++i) {
      const char* role = (i == 0) ? "主程序" : "依赖";
      std::cout << "  " << (i + 1) << ". [" << role << "] " << apply_files[i].file_name << " ("
                << apply_files[i].file_path << ")" << std::endl;
    }
  }

  return 0;
}

int List(const CommandOptions& options) {
  std::string domain_id = options.GetOption("d", options.GetOption("domain", ""));
  std::string status_filter = options.GetOption("status", "");
  std::string format = options.format;

  // Convert status filter
  if (status_filter == "pending") {
    status_filter = "待审核";
  } else if (status_filter == "authorized") {
    status_filter = "已授权";
  } else if (status_filter == "running") {
    status_filter = "运行中";
  } else if (status_filter == "expired") {
    status_filter = "已结束";
  } else if (status_filter == "closed") {
    status_filter = "已关闭";
  } else if (status_filter == "rejected") {
    status_filter = "已拒绝";
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  auto current_user_info = db.GetUserByAuthUserId(current_user);

  auto& api = api_client::Client::Instance();
  std::string token = current_user_info ? current_user_info->token : "";

  std::string domain_code;
  if (!domain_id.empty()) {
    int rc = 0;
    auto domain = ResolveDomain(db, domain_id, rc);
    if (!domain) {
      return rc;
    }
    domain_code = domain->domain_code;
  }

  auto instances = db.GetDomainInstances(domain_code, status_filter);

  std::vector<DomainInstance> own_instances;
  for (const auto& inst : instances) {
    if (inst.creator != current_user) {
      continue;
    }
    own_instances.push_back(inst);
  }

  bool can_refresh_from_backend = api.Enabled() && !token.empty();
  if (!own_instances.empty() && !can_refresh_from_backend) {
    if (!api.Enabled()) {
      output::PrintWarning("后端接口未启用，dv instance list将使用本地实例缓存。");
    } else {
      output::PrintWarning("未获取到token，dv instance list将使用本地实例缓存。");
    }
  }

  std::vector<DomainInstance> filtered_instances;
  for (auto inst : own_instances) {
    bool removed = false;
    if (can_refresh_from_backend) {
      RefreshLocalInstanceForList(db, api, token, inst, removed);
    }
    if (removed) {
      continue;
    }

    if (inst.creator != current_user) {
      continue;
    }
    if (!domain_code.empty() && inst.domain_code != domain_code) {
      continue;
    }
    if (!status_filter.empty() && inst.status != status_filter) {
      continue;
    }

    filtered_instances.push_back(inst);
  }

  std::cout << std::endl;
  std::cout << "安全域实例列表 (共 " << filtered_instances.size() << " 个)" << std::endl;

  if (filtered_instances.empty()) {
    output::PrintInfo("暂无安全域实例。");
    return 0;
  }

  TablePrinter table;
  table.SetHeaders({"#", "安全域实例编号", "实例名称", "所属安全域", "状态", "创建时间"});

  int index = 1;
  for (const auto& inst : filtered_instances) {
    auto domain = db.FindDomainByIdentifier(inst.domain_code);
    std::string domain_name = domain ? domain->name : inst.domain_code;

    table.AddRow({std::to_string(index++), inst.instance_code, inst.name, domain_name, inst.status,
                  inst.created_at});
  }

  if (format == "json") {
    table.PrintJson();
  } else {
    table.Print();
  }

  return 0;
}

int Show(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string section = options.GetOption("section", "all");
  AutoSubmitSummary auto_submit_summary;

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  auto& api = api_client::Client::Instance();
  std::string token;

  {
    if (!api.Enabled()) {
      output::PrintError("后端接口未启用，无法调用 /api/instance/detail");
      return 1;
    }

    auto current_user_info = db.GetUserByAuthUserId(auth_commands::GetCurrentUser());
    token = current_user_info ? current_user_info->token : "";
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instance/detail");
      return 1;
    }

    std::string instance_code = instance->instance_code;
    auto detail_result = api.DetailDomainInstance(token, instance_code);
    if (!detail_result.ok) {
      output::PrintError("调用后端接口失败: 获取实例详情");
      return 1;
    }

    std::string refreshed_status =
        InstanceStatusFromBackend(detail_result.instance.instance_status);
    if (!refreshed_status.empty() && refreshed_status != instance->status) {
      if (!db.UpdateInstanceStatusByCode(instance->instance_code, refreshed_status)) {
        output::PrintError("更新本地实例状态失败");
        return 1;
      }
      instance->status = refreshed_status;
    }
  }

  auto domain = db.FindDomainByIdentifier(instance->domain_code);
  std::string domain_name = domain ? domain->name : instance->domain_code;

  std::cout << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
  std::cout << "                      安全域实例详情" << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;

  if (section == "all" || section == "info") {
    output::PrintSectionHeader("基本信息");

    std::vector<std::pair<std::string, std::string>> items = {
        {"实例编号", instance->instance_code},
        {"实例名称", instance->name},
        {"所属安全域", domain_name},
        {"状态", instance->status},
        {"创建者", ResolveDisplayName(db, instance->creator)},
        {"路径", instance->disk_partition},
        {"创建时间", instance->created_at}};
    output::PrintDetailBox("基本信息", items);
  }

  if (section == "all" || section == "whitelist") {
    std::string instance_code = instance->instance_code;
    SyncInstanceApplyAuditsForShow(db, api, token, *instance, 1, "应用白名单申请");
    auto whitelist_audits = db.GetAudits(instance_code, 1);

    for (auto& audit : whitelist_audits) {
      RefreshApplyAuditFromBackend(db, api, token, audit, "应用白名单申请");
    }

    AutoSubmitWhitelistAuditsForShow(db, *instance, domain.get(), whitelist_audits,
                                     auto_submit_summary);

    struct WhitelistRow {
      std::string apply_code;
      std::string file_name;
      std::string file_path;
      std::string status;
      std::string apply_time;
    };
    std::vector<WhitelistRow> whitelist_rows;
    for (const auto& audit : whitelist_audits) {
      std::string apply_code = audit.apply_code;
      std::string apply_time = audit.apply_time.empty() ? "-" : audit.apply_time;
      if (audit.file_items.empty()) {
        whitelist_rows.push_back({apply_code, "-", "-", audit.status, apply_time});
        continue;
      }
      const FileItem* main_item = GetWhitelistAuditMainItem(audit);
      if (!main_item) {
        whitelist_rows.push_back({apply_code, "-", "-", audit.status, apply_time});
        continue;
      }
      std::string file_path = main_item->file_path.empty() ? "-" : main_item->file_path;
      std::string file_name =
          main_item->file_name.empty()
              ? (main_item->file_path.empty() ? "-" : utils::GetFileName(main_item->file_path))
              : main_item->file_name;
      whitelist_rows.push_back({apply_code, file_name, file_path, audit.status, apply_time});
    }

    output::PrintSectionHeader("应用白名单");
    std::cout << "(共 " << whitelist_rows.size() << " 个)" << std::endl;

    if (whitelist_rows.empty()) {
      output::PrintInfo("暂无应用白名单。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "应用名称", "路径", "状态", "申请时间"});
      for (size_t i = 0; i < whitelist_rows.size(); ++i) {
        table.AddRow({std::to_string(i + 1), whitelist_rows[i].apply_code,
                      whitelist_rows[i].file_name, whitelist_rows[i].file_path,
                      whitelist_rows[i].status, whitelist_rows[i].apply_time});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "exports") {
    SyncInstanceApplyAuditsForShow(db, api, token, *instance, 2, "导出申请");
    auto exports = db.GetAudits(instance->instance_code, 2);

    for (auto& exp : exports) {
      RefreshApplyAuditFromBackend(db, api, token, exp, "导出申请");
    }

    AutoSubmitExportAuditsForShow(db, domain.get(), exports, auto_submit_summary);

    output::PrintSectionHeader("文件导出申请");
    std::cout << "(共 " << exports.size() << " 个)" << std::endl;

    if (exports.empty()) {
      output::PrintInfo("暂无文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "文件名称", "文件数量", "文件大小", "状态", "申请时间"});
      for (size_t i = 0; i < exports.size(); ++i) {
        table.AddRow({std::to_string(i + 1), exports[i].apply_code,
                      internal::BuildExportApplyFileNameSummary(exports[i].file_items),
                      std::to_string(exports[i].file_count),
                      output::FormatFileSize(exports[i].total_file_size), exports[i].status,
                      exports[i].apply_time});
      }
      table.Print();
    }
  }

  if ((section == "all" || section == "whitelist" || section == "exports") &&
      auto_submit_summary.HasAttempts()) {
    std::cout << std::endl;
    ::PrintAutoSubmitSummary(auto_submit_summary);
  }

  return 0;
}

int Start(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  bool force = options.force;

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }
  if (options.HasOption("domain-key")) {
    output::PrintError("参数 --domain-key 已不再支持，请直接执行 dv instance start");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  if (instance->creator != current_user) {
    output::PrintError("只有实例创建者才能启动实例");
    return 4;
  }

  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  if (instance->status != "已授权") {
    if (instance->status == "待审核") {
      output::PrintError("实例尚未审核通过，请等待安全域创建者审核");
    } else if (instance->status == "运行中") {
      output::PrintInfo("实例已经在运行中。");
      return 0;
    } else {
      output::PrintError("实例当前状态为 \"" + instance->status + "\"，无法启动");
    }
    return 7;
  }

  std::cout << std::endl;
  std::cout << "正在启动安全域实例..." << std::endl;

  std::vector<std::pair<std::string, std::string>> confirm_items = {
      {"实例名称", instance->name},
      {"所属安全域", domain_detail->name},
      {"路径", instance->disk_partition},
      {"当前状态", instance->status}};
  output::PrintDetailBox("启动确认", confirm_items);

  if (!force) {
    if (!output::Confirm("确认启动实例？", false)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
  }
  std::string instance_code = instance->instance_code;
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法调用 /api/instance/detail");
    return 1;
  }
  if (token.empty()) {
    output::PrintError("未获取到token，无法调用 /api/instance/detail");
    return 1;
  }

  auto detail_result = api.DetailDomainInstance(token, instance_code);
  if (!detail_result.ok) {
    output::PrintError("调用后端接口失败: 获取实例详情");
    return 1;
  }
  if (detail_result.encrypted_domain_pri_key.empty()) {
    output::PrintError("获取实例详情失败: 缺少 encryptedDomainPriKey");
    return 1;
  }
  if (domain_detail->domain_code.empty()) {
    output::PrintError("解密转发私钥失败: 安全域缺少domainCode");
    return 1;
  }
  if (domain_detail->creator.empty()) {
    std::string refresh_error;
    if (!EnsureDomainCreatorForForwardedSkey(db, api, token, current_user, domain_detail.get(),
                                             refresh_error)) {
      output::PrintError("解密转发私钥失败: " + refresh_error);
      return 1;
    }
  }

  std::string auth_user_id;
  std::string resolve_error;
  if (!ResolveDomainCreatorAuthUserId(*domain_detail, auth_user_id, resolve_error)) {
    output::PrintError("查询安全域创建者失败: " + resolve_error);
    return 1;
  }

  std::string runtime_private_key_hex;
  std::string decrypt_error;
  if (!DecryptForwardedSkeyToPrivateKeyHex(detail_result.encrypted_domain_pri_key, auth_user_id,
                                           runtime_private_key_hex, decrypt_error)) {
    output::PrintError("解析 encryptedDomainPriKey 失败: " + decrypt_error);
    return 1;
  }
  InstanceMountState mount_state;
  std::string mount_error;
  if (!MountInstanceDevice(instance->disk_partition, instance->instance_code,
                           runtime_private_key_hex, mount_state, mount_error)) {
    output::PrintError("启动实例失败：解锁并挂载实例加密盘失败。原因: " + mount_error);
    return 1;
  }
  const std::string& instance_mount_point = mount_state.mount_point;
  auto rollback_mount = [&]() {
    if (mount_state.mounted_here) {
      std::string unmount_error;
      if (!UnmountStartMountPoint(instance_mount_point, unmount_error)) {
        output::PrintWarning("回滚卸载实例挂载点失败: " + unmount_error);
      }
    }
    if (mount_state.opened_here) {
      std::string close_error;
      if (!LuksCloseMapping(mount_state.mapper_name, close_error)) {
        output::PrintWarning("回滚关闭加密盘映射失败: " + close_error);
      }
    }
  };

  auto trammel_add_result = AddStartTrammelDomain(instance_mount_point);
  if (!trammel_add_result.ok) {
    rollback_mount();
    output::PrintError("启动实例失败：内核注册安全域失败。原因: " + trammel_add_result.error);
    return 1;
  }
  int trammel_domain_id = trammel_add_result.domain_id;
  auto rollback_start = [&]() {
    std::string trammel_error;
    RemoveStartTrammelDomain(trammel_domain_id, trammel_error);
    rollback_mount();
  };

  // Direct API call to /api/instance/run
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    if (token.empty()) {
      rollback_start();
      output::PrintError("未获取到token，无法调用 /api/instance/run");
      return 1;
    }
    if (!api.RunDomainInstance(token, instance_code, &backend_result)) {
      rollback_start();
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 启动实例");
      return 1;
    }
  }

  // Update status and persist kernel domain_id
  instance->status = "运行中";
  if (trammel_domain_id > 0) {
    instance->extra = WithTrammelDomainId(instance->extra, trammel_domain_id);
  }
  instance->extra = WithForwardedSkey(instance->extra, detail_result.encrypted_domain_pri_key);
  if (mount_state.luks_formatted) {
    // First start initialized the LUKS container; record its UUID as the stable volume identity.
    std::string resolved_device;
    if (utils::ResolveRealPath(instance->disk_partition, resolved_device)) {
      std::string new_volume_id;
      long long new_volume_size = 0;
      if (utils::GetBlockDeviceVolumeInfo(resolved_device, new_volume_id, new_volume_size) &&
          !new_volume_id.empty()) {
        instance->volume_id = new_volume_id;
        instance->volume_size = new_volume_size;
      }
    }
  }
  if (!db.SaveDomainInstance(*instance)) {
    rollback_start();
    output::PrintError("启动实例失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已启动！");
  std::cout << "状态: 运行中" << std::endl;
  std::cout << "挂载点: " << instance_mount_point << std::endl;

  return 0;
}

int DeleteInstance(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  bool force = options.force;

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  if (instance->creator != current_user) {
    output::PrintError("只有实例创建者才能删除实例");
    return 4;
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
  }

  const std::string effective_status = ResolveDeleteEffectiveStatus(db, api, token, *instance);
  const bool should_format = (effective_status == "运行中");

  internal::DeleteFormatTarget format_target;
  bool format_target_ready = false;
  std::vector<std::string> cleanup_warnings;
  auto append_cleanup_warning = [&](const std::string& warning) {
    cleanup_warnings.push_back(warning);
  };
  if (should_format) {
    std::string format_target_error;
    format_target_ready = ResolveStandaloneDiskPartitionTarget(instance->disk_partition,
                                                               format_target, format_target_error);
    if (!format_target_ready) {
      if (!force) {
        output::PrintError("删除实例失败：无法确认待格式化设备。原因: " + format_target_error);
        return 1;
      }
      append_cleanup_warning("无法确认待格式化设备，本地磁盘未清理。原因: " + format_target_error);
    }
  }

  if (!force) {
    std::cout << std::endl;
    if (should_format) {
      output::PrintWarning("删除安全域实例后，实例内的所有数据将无法恢复。");
    }
    if (!output::Confirm("确认删除实例 \"" + instance->name + "\"？", false)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  if (should_format && format_target_ready) {
    std::cout << std::endl;
    output::PrintWarning("删除实例会卸载并格式化对应磁盘分区，所有数据将无法恢复。");
    output::PrintDetailBox(
        "格式化确认",
        {{"实例名称", instance->name},
         {"实例路径", instance->disk_partition},
         {"挂载点", format_target.mount_point.empty() ? "未挂载" : format_target.mount_point},
         {"设备路径", format_target.device_path},
         {"目标文件系统", "ext4"}});
    output::PrintInfo("请输入以下设备路径以确认格式化：");
    output::PrintInfo(format_target.device_path);
    if (!utils::ConfirmExactInput("设备路径", format_target.device_path)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string instance_code = instance->instance_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instance/delete");
      return 1;
    }
    if (!api.DeleteDomainInstance(token, instance_code, &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 删除实例");
      return 1;
    }
  }

  bool device_formatted = false;
  if (should_format) {
    const bool best_effort_cleanup = force;
    int trammel_domain_id = ParseTrammelDomainId(instance->extra);
    if (trammel_domain_id > 0) {
      std::string trammel_error;
      if (!RemoveDeleteTrammelDomain(trammel_domain_id, trammel_error)) {
        if (!best_effort_cleanup) {
          output::PrintError("删除实例失败：内核移除安全域失败。原因: " + trammel_error);
          return 1;
        }
        append_cleanup_warning("内核安全域未完全清理。原因: " + trammel_error);
      }
    } else {
      if (!best_effort_cleanup) {
        output::PrintError("删除实例失败：实例处于运行中，但未找到内核domain_id。");
        return 1;
      }
      append_cleanup_warning("未找到有效的 trammel_domain_id，内核安全域可能残留。");
    }

    if (format_target_ready) {
      std::string unmount_error;
      bool unmounted_ok = true;
      if (!format_target.mount_point.empty()) {
        unmounted_ok = UnmountDeleteMountPoint(format_target.mount_point, unmount_error);
      }
      std::string luks_close_error;
      bool luks_closed_ok = true;
      if (unmounted_ok && utils::FileExists(LuksMapperPathForInstance(instance->instance_code))) {
        luks_closed_ok =
            LuksCloseMapping(LuksMapperNameForInstance(instance->instance_code), luks_close_error);
      }
      if (!unmounted_ok) {
        if (!best_effort_cleanup) {
          output::PrintError(
              "删除实例失败：卸载实例挂载点失败。后端实例可能已删除，本地分区未完成清理。原因: " +
              unmount_error);
          return 1;
        }
        append_cleanup_warning("卸载实例挂载点失败，挂载点未卸载，已跳过格式化。原因: " +
                               unmount_error);
      } else if (!luks_closed_ok) {
        if (!best_effort_cleanup) {
          output::PrintError(
              "删除实例失败：关闭加密盘映射失败。后端实例可能已删除，本地分区未完成清理。原因: " +
              luks_close_error);
          return 1;
        }
        append_cleanup_warning("关闭加密盘映射失败，已跳过格式化。原因: " + luks_close_error);
      } else {
        std::string mkfs_error;
        if (!FormatDeviceExt4(format_target.device_path, mkfs_error)) {
          if (!best_effort_cleanup) {
            output::PrintError(
                "删除实例失败：格式化实例磁盘分区失败。后端实例可能已删除，本地分区未完成清理。原因"
                ": " +
                mkfs_error);
            return 1;
          }
          append_cleanup_warning("格式化实例磁盘分区失败，磁盘未格式化。原因: " + mkfs_error);
        } else {
          device_formatted = true;
        }
      }
    }
  }

  if (!db.DeleteInstanceByCode(instance->instance_code)) {
    output::PrintError("删除实例失败");
    return 1;
  }

  std::cout << std::endl;
  if (should_format && device_formatted) {
    output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已删除，设备 \"" +
                         format_target.device_path + "\" 已格式化为 ext4。");
  } else if (should_format) {
    output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已删除。");
  } else {
    output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已删除，未格式化对应磁盘。");
  }
  if (!cleanup_warnings.empty()) {
    output::PrintWarning("实例已删除，但本地清理未完成。");
    for (const auto& warning : cleanup_warnings) {
      output::PrintWarning(warning);
    }
  }

  return 0;
}

int AddWhitelist(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string app_path = options.GetOption("p", options.GetOption("path"));
  std::string reason = options.GetOption("reason", "");

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }
  if (app_path.empty()) {
    output::PrintError("请提供应用程序路径 (-p 或 --path)");
    return 2;
  }

  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(reason, 500, "申请原因不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  if (instance->creator != current_user) {
    output::PrintError("只有实例创建者才能修改应用白名单");
    return 4;
  }
  if (instance->status != "运行中") {
    output::PrintError("实例 \"" + instance->name + "\" 不在运行状态，无法添加应用白名单");
    return 7;
  }

  std::string normalized_path = utils::NormalizePath(app_path);
  if (!utils::FileExists(normalized_path)) {
    output::PrintError("文件不存在: " + normalized_path);
    return 2;
  }

  api_client::Client::ApplyFile acl_file;
  std::string apply_file_error;
  if (!internal::BuildApplyFileFromPath(normalized_path, acl_file, apply_file_error)) {
    output::PrintError(apply_file_error);
    return 2;
  }
  acl_file.is_master = 1;

  auto acl_files = ParseAclFiles(instance->acl);
  auto whitelist_audits = db.GetAudits(instance->instance_code, 1);
  auto effective_acl = BuildEffectiveWhitelistAcl(acl_files, whitelist_audits);
  auto existing_files = effective_acl.files;
  for (const auto& f : existing_files) {
    if (NormalizeWhitelistPathForMatch(f.file_path) == normalized_path) {
      output::PrintError("应用 \"" + utils::GetFileName(app_path) + "\" 已在应用白名单中");
      return 6;
    }
  }

  existing_files.push_back(acl_file);
  size_t new_acl_file_index = existing_files.size() - 1;
  instance->acl = BuildAclJson(existing_files);
  UpdateWhitelistFromAcl(*instance, existing_files);

  std::string token;
  auto current_user_info = db.GetUserByAuthUserId(current_user);
  if (current_user_info) {
    token = current_user_info->token;
  }
  std::string apply_reason = reason.empty() ? "申请应用白名单" : reason;
  std::string instance_code = instance->instance_code;

  // Direct API call
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instanceApply/create");
      return 1;
    }

    auto apply_files_result = internal::BuildWhitelistApplyFiles(normalized_path, acl_file);
    if (!apply_files_result.ok) {
      output::PrintError("构建应用白名单申请文件列表失败: " + apply_files_result.error);
      return 1;
    }
    if (!apply_files_result.skipped_virtual_deps.empty()) {
      output::PrintWarning("已跳过无真实路径的动态依赖项: " +
                           utils::Join(apply_files_result.skipped_virtual_deps, ", "));
    }

    auto apply_files = apply_files_result.files;
    auto apply_result = api.CreateInstanceApply(1, apply_reason, instance_code, apply_files, token);
    if (!apply_result.ok) {
      if (PrintAccountArrearsBlock(apply_result.backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 添加应用白名单申请");
      return 1;
    }
    if (apply_result.apply_code.empty()) {
      output::PrintError("后端未返回applyCode，无法写入申请记录");
      return 1;
    }
    if (apply_result.file_list.size() != apply_files.size()) {
      output::PrintError("后端返回的fileList数量与申请文件数量不一致");
      return 1;
    }

    for (size_t i = 0; i < apply_files.size(); ++i) {
      apply_files[i].file_code = apply_result.file_list[i].file_code;
    }
    existing_files[new_acl_file_index].file_code = apply_files.front().file_code;
    instance->acl = BuildAclJson(existing_files);
    UpdateWhitelistFromAcl(*instance, existing_files);

    Audit audit;
    audit.apply_code = apply_result.apply_code;
    audit.apply_type = 1;
    audit.instance_code = instance_code;
    audit.domain_code = instance->domain_code;
    audit.applicant = current_user;
    audit.file_count = static_cast<int>(apply_files.size());
    audit.total_file_size = 0;
    audit.status = "待审核";
    audit.apply_time = utils::GetCurrentTimestamp();
    audit.reason = apply_reason;
    audit.file_items.reserve(apply_files.size());
    for (const auto& apply_file : apply_files) {
      FileItem file_item;
      file_item.file_code = apply_file.file_code;
      file_item.file_name = apply_file.file_name;
      file_item.file_path = apply_file.file_path;
      file_item.file_hash = apply_file.file_hash;
      file_item.file_size = apply_file.file_size;
      file_item.is_master = apply_file.is_master;
      audit.total_file_size += apply_file.file_size;
      audit.file_items.push_back(file_item);
    }
    if (!db.CreateAudit(audit)) {
      output::PrintError("写入申请记录失败");
      return 1;
    }
  }

  if (!db.UpdateDomainInstanceAuthFileAndAclByCode(instance->instance_code, instance->auth_file,
                                                   instance->acl)) {
    output::PrintError("保存应用白名单失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("已将应用 \"" + utils::GetFileName(app_path) + "\" 添加到实例 \"" +
                       instance->name + "\" 的应用白名单。");

  std::cout << std::endl << "当前应用白名单:" << std::endl;
  for (size_t i = 0; i < existing_files.size(); ++i) {
    std::cout << "  " << (i + 1) << ". " << utils::GetFileName(existing_files[i].file_path) << " ("
              << existing_files[i].file_path << ")" << std::endl;
  }

  return 0;
}

int RemoveWhitelist(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string app_path = options.GetOption("p", options.GetOption("path"));

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }
  if (app_path.empty()) {
    output::PrintError("请提供应用程序路径或名称 (-p 或 --path)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  if (instance->creator != current_user) {
    output::PrintError("只有实例创建者才能修改应用白名单");
    return 4;
  }
  if (instance->status != "运行中") {
    output::PrintError("实例 \"" + instance->name + "\" 不在运行状态，无法移除应用白名单");
    return 7;
  }

  auto acl_files = ParseAclFiles(instance->acl);
  auto whitelist_audits = db.GetAudits(instance->instance_code, 1);
  auto effective_acl = BuildEffectiveWhitelistAcl(acl_files, whitelist_audits);
  auto existing_files = effective_acl.files;
  bool removed = false;
  std::string removed_name;
  api_client::Client::ApplyFile removed_file;
  std::vector<api_client::Client::ApplyFile> remaining;
  remaining.reserve(existing_files.size());
  std::string normalized_app_path = utils::NormalizePath(app_path);
  for (const auto& f : existing_files) {
    if (!removed && (NormalizeWhitelistPathForMatch(f.file_path) == normalized_app_path ||
                     utils::GetFileName(f.file_path) == app_path)) {
      removed = true;
      removed_name = utils::GetFileName(f.file_path);
      removed_file = f;
      continue;
    }
    remaining.push_back(f);
  }
  if (!removed) {
    output::PrintError("应用 \"" + app_path + "\" 不在应用白名单中");
    return 5;
  }

  int trammel_domain_id = ParseTrammelDomainId(instance->extra);
  if (trammel_domain_id <= 0) {
    output::PrintError("实例缺少有效的 trammel_domain_id，无法同步移除内核应用白名单");
    return 7;
  }
  if (removed_file.file_hash.empty()) {
    output::PrintError("应用白名单记录缺少 file_hash，无法同步移除内核应用白名单: " +
                       removed_file.file_path);
    return 7;
  }

  auto& api = api_client::Client::Instance();
  bool should_sync_backend = api.Enabled();
  std::string token;
  std::string backend_apply_code;
  std::string backend_file_code;
  if (should_sync_backend) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instanceApply/removeWhitelist");
      return 1;
    }

    auto backend_target = ResolveRemoveWhitelistBackendTarget(db, *instance, removed_file);
    if (!backend_target.ok) {
      output::PrintError("无法解析应用白名单移除所需的 applyCode/fileCode: " +
                         backend_target.error);
      return 7;
    }
    backend_apply_code = backend_target.apply_code;
    backend_file_code = backend_target.file_code;
  }

  auto ioctl_result =
      RemoveProcWhitelistByIoctl(trammel_domain_id, removed_file.file_path, removed_file.file_hash);
  if (!ioctl_result.ok) {
    output::PrintError("移除内核应用白名单失败: " + removed_file.file_path + " (" +
                       ioctl_result.error + ")");
    return 1;
  }
  if (ioctl_result.already_absent) {
    output::PrintWarning("内核中未找到该应用白名单，继续清理本地记录: " + removed_file.file_path);
  }

  if (should_sync_backend) {
    api_client::Client::BackendResultMeta backend_result;
    if (!api.RemoveInstanceApplyWhitelist(token, backend_apply_code, backend_file_code,
                                          &backend_result)) {
      std::string detail =
          backend_result.result_desc.empty()
              ? "调用 /api/instanceApply/removeWhitelist 失败"
              : ("调用 /api/instanceApply/removeWhitelist 失败: " + backend_result.result_desc);
      output::PrintWarning("后端同步移除应用白名单失败: " + removed_file.file_path + " (" + detail +
                           ")");
    }
  }

  instance->acl = BuildAclJson(remaining);
  UpdateWhitelistFromAcl(*instance, remaining);
  if (!db.UpdateDomainInstanceAuthFileAndAclByCode(instance->instance_code, instance->auth_file,
                                                   instance->acl)) {
    output::PrintError("移除应用白名单失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("已将应用 \"" + removed_name + "\" 从实例 \"" + instance->name +
                       "\" 的应用白名单中移除。");

  std::cout << std::endl << "当前应用白名单:" << std::endl;
  if (remaining.empty()) {
    std::cout << "  (无)" << std::endl;
  } else {
    for (size_t i = 0; i < remaining.size(); ++i) {
      std::cout << "  " << (i + 1) << ". " << utils::GetFileName(remaining[i].file_path) << " ("
                << remaining[i].file_path << ")" << std::endl;
    }
  }

  return 0;
}

int ImportFile(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string file_path = options.GetOption("f", options.GetOption("file"));

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }
  if (file_path.empty()) {
    output::PrintError("请提供要导入的文件路径 (-f 或 --file)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  if (instance->status != "运行中") {
    output::PrintError("实例 \"" + instance->name + "\" 不在运行状态，无法导入文件");
    return 7;
  }

  if (!utils::FileExists(file_path)) {
    output::PrintError("文件不存在: " + file_path);
    return 9;
  }

  // Get domain detail to retrieve private key for decryption
  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(auth_commands::GetCurrentUser());
    if (current_user_info) {
      token = current_user_info->token;
    }
  }

  std::string file_name = utils::GetFileName(file_path);
  std::string dest_dir;
  std::string root_error;
  if (!utils::ResolveDiskRootDir(instance->disk_partition, dest_dir, root_error)) {
    output::PrintError("无法确定实例挂载目录，无法导入文件。原因: " + root_error);
    return 1;
  }
  if (!dest_dir.empty() && dest_dir.back() != '/' && dest_dir.back() != '\\') {
    dest_dir += "/";
  }

  // Check if it's a sealed file (encrypted)
  bool is_sealed_file =
      file_name.length() > 7 && file_name.substr(file_name.length() - 7) == ".sealed";

  // Determine destination file name
  std::string dest_file_name = file_name;
  if (is_sealed_file) {
    dest_file_name = file_name.substr(0, file_name.length() - 7);
  }
  std::string dest_path = dest_dir + dest_file_name;
  dest_path = encrypt_utils::EnsureUniquePath(dest_path);

  std::cout << std::endl;

  int result = 0;
  if (is_sealed_file) {
    std::string private_key_hex;
    if (!instance->extra.empty()) {
      auto extra_obj = json_helper::ParseJsonObject(instance->extra);
      auto forwarded_it = extra_obj.find(k_forwarded_skey_key);
      if (forwarded_it != extra_obj.end() && !forwarded_it->second.empty()) {
        if (!api.Enabled()) {
          output::PrintError("后端接口未启用，无法解析 forwarded_skey");
          return 1;
        }
        if (token.empty()) {
          output::PrintError("未获取到token，无法解析 forwarded_skey");
          return 1;
        }

        std::string auth_user_id;
        std::string resolve_error;
        if (!ResolveDomainCreatorAuthUserId(*domain_detail, auth_user_id, resolve_error)) {
          output::PrintError("查询安全域创建者失败: " + resolve_error);
          return 1;
        }

        std::string decrypt_error;
        if (!DecryptForwardedSkeyToPrivateKeyHex(forwarded_it->second, auth_user_id,
                                                 private_key_hex, decrypt_error)) {
          output::PrintError("解析 forwarded_skey 失败: " + decrypt_error);
          return 1;
        }
      } else {
        std::string decrypt_error;
        if (!ResolveStoredDomainPrivateKeyHex(api, token, *domain_detail, private_key_hex,
                                              decrypt_error)) {
          output::PrintError("解密安全域私钥失败: " + decrypt_error);
          return 1;
        }
      }
    } else {
      std::string decrypt_error;
      if (!ResolveStoredDomainPrivateKeyHex(api, token, *domain_detail, private_key_hex,
                                            decrypt_error)) {
        output::PrintError("解密安全域私钥失败: " + decrypt_error);
        return 1;
      }
    }

    if (private_key_hex.empty()) {
      output::PrintError("未找到安全域私钥，无法解密文件");
      return 5;
    }

    std::cout << "正在解密并导入文件..." << std::endl;
    result = encrypt_utils::DecryptFile(file_path, dest_path, private_key_hex);

    if (result != 0) {
      output::PrintError("文件解密失败，错误码: " + std::to_string(result));
      return 1;
    }

    std::cout << "████████████████████████████████████████ 100%" << std::endl;
    std::cout << std::endl;
    output::PrintSuccess("解密导入成功！");
  } else {
    // Unencrypted file - just copy
    std::cout << "正在导入文件..." << std::endl;
    result = encrypt_utils::CopyFile(file_path, dest_path);

    if (result != 0) {
      output::PrintError("文件复制失败");
      return 1;
    }

    std::cout << "████████████████████████████████████████ 100%" << std::endl;
    std::cout << std::endl;
    output::PrintSuccess("导入成功！");
  }

  std::cout << "源文件: " << file_path << std::endl;
  std::cout << "目标实例: " << instance->name << std::endl;
  std::cout << "目标文件: " << dest_path << std::endl;

  return 0;
}

int ExportFile(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string files_str = options.GetOption("f", options.GetOption("files"));
  std::string reason = options.GetOption("reason", "");
  std::string apply_reason = reason.empty() ? "无" : reason;

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }
  if (files_str.empty()) {
    output::PrintError("请提供要导出的文件路径 (-f 或 --files)");
    return 2;
  }

  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(reason, 500, "申请原因不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  if (instance->status != "运行中") {
    output::PrintError("实例 \"" + instance->name + "\" 不在运行状态，无法导出文件");
    return 7;
  }

  auto file_paths = utils::Split(files_str, ',');
  if (file_paths.empty()) {
    output::PrintError("请至少提供一个文件路径");
    return 2;
  }

  std::string instance_root_dir;
  std::string root_error;
  if (!utils::ResolveDiskRootDir(instance->disk_partition, instance_root_dir, root_error)) {
    output::PrintError("无法确定实例挂载目录，无法提交导出申请。原因: " + root_error);
    return 1;
  }

  auto ownership_check = CollectPathsOutsideInstanceRoot(instance_root_dir, file_paths);
  if (!ownership_check.ok) {
    output::PrintError(ownership_check.error);
    return 1;
  }
  if (!ownership_check.invalid_paths.empty()) {
    output::PrintError("以下文件不在安全域实例 \"" + instance->name + "\" 的路径 \"" +
                       instance_root_dir + "\" 下，无法提交导出申请：");
    for (const auto& invalid_path : ownership_check.invalid_paths) {
      std::cerr << "  " << invalid_path << std::endl;
    }
    return 2;
  }

  std::vector<FileItem> file_items;
  file_items.reserve(file_paths.size());
  long long total_size = 0;
  for (const auto& path : file_paths) {
    if (!utils::FileExists(path)) {
      output::PrintError("文件不存在: " + path);
      return 9;
    }
    long long size = utils::GetFileSize(path);
    if (size < 0) {
      output::PrintError("无法获取文件大小: " + path);
      return 2;
    }
    std::string hash = utils::Sha256File(path);
    if (hash.empty()) {
      output::PrintError("计算文件hash失败: " + path);
      return 2;
    }
    FileItem item;
    item.file_name = utils::GetFileName(path);
    item.file_path = path;
    item.file_hash = hash;
    item.file_size = size;
    file_items.push_back(item);
    total_size += size;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  std::string token;
  auto current_user_info = db.GetUserByAuthUserId(current_user);
  if (current_user_info) {
    token = current_user_info->token;
  }

  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法创建导出申请");
    return 1;
  }

  std::string instance_code = instance->instance_code;
  std::vector<api_client::Client::ApplyFile> apply_files;
  apply_files.reserve(file_items.size());
  for (const auto& item : file_items) {
    api_client::Client::ApplyFile f;
    f.file_name = item.file_name;
    f.file_path = item.file_path;
    f.file_hash = item.file_hash;
    f.file_size = item.file_size;
    apply_files.push_back(f);
  }
  if (token.empty()) {
    output::PrintError("未获取到token，无法调用 /api/instanceApply/create");
    return 1;
  }

  auto apply_result = api.CreateInstanceApply(2, apply_reason, instance_code, apply_files, token);
  if (!apply_result.ok) {
    if (PrintAccountArrearsBlock(apply_result.backend_result)) {
      return 1;
    }
    output::PrintError("调用后端接口失败: 创建导出申请");
    return 1;
  }
  if (apply_result.apply_code.empty()) {
    output::PrintError("后端未返回applyCode，无法创建导出申请");
    return 1;
  }
  if (apply_result.file_list.size() != apply_files.size()) {
    output::PrintError("后端返回的fileList数量与申请文件数量不一致");
    return 1;
  }

  for (size_t i = 0; i < file_items.size(); ++i) {
    file_items[i].file_code = apply_result.file_list[i].file_code;
    file_items[i].status = "待审核";
  }

  Audit request;
  request.apply_code = apply_result.apply_code;
  request.apply_type = 2;
  request.instance_code = instance_code;
  request.domain_code = instance->domain_code;
  request.applicant = current_user;
  request.file_count = static_cast<int>(file_items.size());
  request.total_file_size = total_size;
  request.status = "待审核";
  request.apply_time = utils::GetCurrentTimestamp();
  request.reason = apply_reason;
  request.file_items = file_items;

  if (!db.CreateAudit(request)) {
    output::PrintError("创建导出申请失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("文件导出申请已提交！");

  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", request.apply_code},
      {"实例名称", instance->name},
      {"文件数量", std::to_string(request.file_count)},
      {"文件大小", output::FormatFileSize(request.total_file_size)},
      {"状态", request.status},
      {"申请时间", request.apply_time},
      {"导出原因", reason.empty() ? "-" : reason}};
  output::PrintDetailBox("导出申请详情", items);

  std::cout << std::endl << "申请导出的文件:" << std::endl;
  for (size_t i = 0; i < file_items.size(); ++i) {
    std::cout << "  " << (i + 1) << ". " << file_items[i].file_name << std::endl;
  }

  std::cout << std::endl << "请等待安全域创建者审核。" << std::endl;

  return 0;
}

void PrintHelp() {
  std::cout << "安全域实例管理命令 (dv instance)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  cli_support::PrintActionList(kActions);
  std::cout << std::endl;
  std::cout << "create 选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  所属安全域 (必填)" << std::endl;
  std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
  std::cout << "  --disk <路径>          独立磁盘分区挂载点 (必填)" << std::endl;
  std::cout << "  --whitelist <路径>     应用白名单主程序路径" << std::endl;
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  筛选指定安全域" << std::endl;
  std::cout << "  --status <状态>        按状态筛选" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" "
               "--disk /data/safebox"
            << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" "
               "--disk /data/safebox --whitelist /usr/bin/ls"
            << std::endl;
  std::cout << "  dv instance list" << std::endl;
  std::cout << "  dv instance show \"开发实例1\"" << std::endl;
  std::cout << "  dv instance start \"开发实例1\"" << std::endl;
  std::cout << "  说明: instance add-whitelist/export 的 --reason 最多500字符" << std::endl;
  std::cout << "  dv instance export \"开发实例1\" -f \"/data/report.pdf\" "
               "--reason \"项目汇报\""
            << std::endl;
}

void PrintCreateHelp() {
  std::cout << "创建安全域实例 (dv instance create)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance create [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  所属安全域名称、安全域编号或公钥 (必填)" << std::endl;
  std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
  std::cout << "  --disk <设备路径>      独立磁盘分区块设备路径 (必填)" << std::endl;
  std::cout << "  --whitelist <路径>     应用白名单主程序路径" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  --disk 必须是磁盘分区的块设备路径（如 /dev/sdb1），且当前未被挂载或占用。"
            << std::endl;
  std::cout << "  设备将作为 LUKS 加密盘使用，加密密钥为安全域私钥。" << std::endl;
  std::cout << "  空白盘会在首次启动实例时自动初始化（luksFormat + ext4）。" << std::endl;
  std::cout << "  启动实例时会自动解锁加密盘并挂载到 /mnt/<实例编号>。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" --disk /dev/sdb1"
            << std::endl;
  std::cout << "  dv instance create -d \"财务域\" -n \"财务实例\" --disk /dev/sdc1 "
               "--whitelist /usr/bin/ls"
            << std::endl;
}

void PrintListHelp() {
  std::cout << "查看实例列表 (dv instance list)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance list [选项]" << std::endl;
  std::cout << "说明: 默认只展示当前账号创建的安全域实例" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  筛选指定安全域" << std::endl;
  std::cout << "  --status <状态>        按状态筛选: running/closed/pending" << std::endl;
  std::cout << "  --format <格式>        输出格式: table/json" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance list" << std::endl;
  std::cout << "  dv instance list -d \"研发数据域\"" << std::endl;
  std::cout << "  dv instance list --status running" << std::endl;
}

void PrintShowHelp() {
  std::cout << "查看实例详情 (dv instance show)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance show <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --section <info|whitelist|exports|all>  仅显示指定部分，默认为 all" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  show 会调用 /api/instance/detail 刷新实例状态。" << std::endl;
  std::cout << "  当 section 为 all/whitelist/exports 时，会自动提交尚未提交过的已授权申请。"
            << std::endl;
  std::cout << "  自动提交后会展示本次验证成功和失败的授权列表。" << std::endl;
  std::cout << "  应用白名单按申请编号展示，文件导出申请按申请编号 + 文件编号展示。" << std::endl;
  std::cout << "  结果列表只包含本次实际尝试项，不包含已提交过而被跳过的历史项。" << std::endl;
  std::cout << "  section=info 仅显示基本信息，不会触发自动提交。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance show \"开发实例1\"" << std::endl;
  std::cout << "  dv instance show \"开发实例1\" --section exports" << std::endl;
}

void PrintStartHelp() {
  std::cout << "启动安全域实例 (dv instance start)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance start <实例名称或编号> [--force]" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 启动时会调用 /api/instance/detail 获取 encryptedDomainPriKey，"
               "并在内存中解密为安全域私钥。"
            << std::endl;
  std::cout << "说明: 若实例详情缺少 encryptedDomainPriKey，则启动失败。" << std::endl;
  std::cout << "说明: 启动时会用安全域私钥解锁实例 LUKS 加密盘（空白盘首次启动自动初始化），"
               "并挂载到 /mnt/<实例编号>；设备已被挂载或占用时启动失败。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "注意: 只有状态为\"已授权\"的实例才能启动。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance start \"开发实例1\"" << std::endl;
}

void PrintDeleteHelp() {
  std::cout << "删除安全域实例 (dv instance delete)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance delete <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --force  "
               "跳过删除确认；运行中实例仍需输入设备路径确认格式化，本地清理失败时仍删除实例并告警"
            << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  运行中的实例会卸载、关闭加密盘映射并格式化对应块设备；"
               "非运行中的实例只删除实例记录，不格式化磁盘。"
            << std::endl;
  std::cout << "  删除运行中实例前会要求输入待格式化设备路径，必须与提示内容完全一致。"
            << std::endl;
  std::cout
      << "  使用 --force "
         "时，若后端删除成功但本地卸载、格式化或内核清理失败，实例记录仍会删除，并输出残留警告。"
      << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance delete \"开发实例1\"" << std::endl;
  std::cout << "  dv instance delete \"开发实例1\" --force" << std::endl;
}

void PrintAddWhitelistHelp() {
  std::cout << "添加应用白名单 (dv instance add-whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance add-whitelist <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -p, --path <路径>  要添加的应用程序路径 (必填)" << std::endl;
  std::cout << "  --reason <原因>    申请原因 (可选，最多500字符)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance add-whitelist \"开发实例1\" --path "
               "\"C:\\\\Program Files\\\\App\\\\app.exe\""
            << std::endl;
}

void PrintRemoveWhitelistHelp() {
  std::cout << "移除应用白名单 (dv instance remove-whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance remove-whitelist <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -p, --path <路径>  要移除的应用程序路径或名称 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance remove-whitelist \"开发实例1\" --path "
               "\"C:\\\\Program Files\\\\App\\\\app.exe\""
            << std::endl;
}

void PrintImportHelp() {
  std::cout << "导入文件至实例 (dv instance import)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance import <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -f, --file <文件路径>  要导入的文件路径 (必填，可多次指定)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance import \"开发实例1\" -f /path/to/file.docx" << std::endl;
  std::cout << "  dv instance import \"开发实例1\" -f file1.xlsx -f file2.pdf" << std::endl;
}

void PrintExportHelp() {
  std::cout << "申请导出文件 (dv instance export)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance export <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -f, --files <文件路径列表>  要导出的文件路径列表 (必填，逗号分隔)" << std::endl;
  std::cout << "  --reason <原因>        导出原因 (可选，最多500字符)" << std::endl;
  std::cout << std::endl;
  std::cout << "注意: 导出文件必须位于该安全域实例路径下，且文件导出需要安全域创建者审核。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance export \"开发实例1\" --files \"/data/report.pdf,/data/result.csv\""
               " --reason \"项目汇报\""
            << std::endl;
}

void PrintActionHelp(const std::string& action) {
  cli_support::PrintActionHelp(action, kActions, PrintHelp);
}

}  // namespace instance_commands
