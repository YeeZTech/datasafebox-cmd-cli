#include "cli/commands/instance/common.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::AggregateWhitelistApplyState;
using services::AggregateWhitelistApplyStatus;
using services::AutoSubmitSummary;
using services::BuildAclJson;
using services::ChooseApplicant;
using services::DomainKeyService;
using services::GetWhitelistAuditMainItem;
using services::InstanceStatusFromBackend;
using services::IsNullLiteral;
using services::ParseAclFiles;
using services::ParseTrammelDomainId;
using services::RefreshApplyAuditFromBackend;
using services::RefreshLocalInstanceForList;
using services::ResolveDeleteEffectiveStatus;
using services::SyncInstanceApplyAuditsForShow;
using services::WithForwardedSkey;
using services::WithTrammelDomainId;
using storage::InstanceMountState;

namespace instance_commands {

std::string NormalizeWhitelistPathForMatch(const std::string& path) {
  if (path.empty()) {
    return "";
  }
  return utils::NormalizePath(path);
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

}  // namespace instance_commands
