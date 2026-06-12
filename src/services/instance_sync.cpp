#include "services/instance_sync.h"

#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "net/sentry_client.h"
#include "services/backend_labels.h"
#include "services/instance_extra.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace services {
namespace {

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

struct InstanceApplyGroup {
  std::string apply_code;
  std::string apply_time;
  std::string auth_user_id;
  std::vector<api_client::Client::InstanceApplyListItem> items;
};

}  // namespace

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

}  // namespace services
