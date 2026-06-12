#include "cli/commands/audit/common.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using services::AggregateWhitelistApplyState;
using services::AggregateWhitelistApplyStatus;
using services::ChooseApplicant;
using services::ChooseCreator;
using services::DisplayNullableText;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::IsNullLiteral;

namespace audit_commands {

std::string BuildAuditFilePath(const DomainInstance& instance, const std::string& file_name) {
  if (instance.disk_partition.empty() || file_name.empty()) {
    return file_name;
  }
  std::string path;
  std::string root_error;
  if (!utils::ResolveDiskRootDir(instance.disk_partition, path, root_error)) {
    path = instance.disk_partition;
  }
  if (path.back() != '/' && path.back() != '\\') {
    path += "/";
  }
  path += file_name;
  return path;
}

std::string ApplyAuditLabel(int apply_type) {
  switch (apply_type) {
    case 1:
      return "应用白名单申请";
    case 2:
      return "文件导出申请";
    default:
      return "申请";
  }
}

std::string ApplyAuditReasonLabel(int apply_type) {
  return apply_type == 1 ? "申请原因" : "导出原因";
}

std::string ApplyAuditFilesTitle(int apply_type) {
  return apply_type == 1 ? "申请应用白名单的文件:" : "申请导出的文件:";
}

std::string ApplyAuditReadOnlyAction(int apply_type) {
  return apply_type == 1 ? "审核应用白名单申请" : "审核文件导出申请";
}


void MergeCreatorDomainCacheFromListItem(Domain* domain,
                                         const api_client::Client::DomainListItem& remote,
                                         const std::string& current_user) {
  if (!domain) {
    return;
  }

  if (HasMeaningfulText(remote.domain_code)) {
    domain->domain_code = remote.domain_code;
  }
  if (HasMeaningfulText(remote.domain_name)) {
    domain->name = remote.domain_name;
  }
  if (HasMeaningfulText(remote.domain_public_key)) {
    domain->public_key = remote.domain_public_key;
  }
  if (HasMeaningfulText(remote.domain_private_key)) {
    domain->private_key = remote.domain_private_key;
  }
  if (remote.domain_status >= 0) {
    domain->status = DomainStatusFromBackend(remote.domain_status);
  }
  if (domain->creator.empty() && HasMeaningfulText(current_user)) {
    domain->creator = current_user;
  }

  std::string now = utils::GetCurrentTimestamp();
  if (domain->created_at.empty()) {
    domain->created_at = now;
  }
  domain->updated_at = now;
}

DomainInstance MergeAuditInstanceFromBackend(
    const DomainInstance* local_instance,
    const api_client::Client::InstanceListItem& remote_instance,
    const std::string& fallback_domain_code) {
  DomainInstance merged = local_instance ? *local_instance : DomainInstance();
  if (HasMeaningfulText(remote_instance.instance_code)) {
    merged.instance_code = remote_instance.instance_code;
  }
  if (HasMeaningfulText(remote_instance.domain_code)) {
    merged.domain_code = remote_instance.domain_code;
  } else if (merged.domain_code.empty()) {
    merged.domain_code = fallback_domain_code;
  }
  if (remote_instance.instance_status >= 0) {
    merged.status = InstanceStatusFromBackend(remote_instance.instance_status);
  } else if (merged.status.empty()) {
    merged.status = "未知";
  }
  if (merged.name.empty() && HasMeaningfulText(remote_instance.instance_name)) {
    merged.name = remote_instance.instance_name;
  }
  std::string creator = ChooseCreator(remote_instance.auth_user_id, merged.creator);
  if (HasMeaningfulText(creator)) {
    merged.creator = creator;
  }
  if (merged.created_at.empty() && HasMeaningfulText(remote_instance.create_time)) {
    merged.created_at = remote_instance.create_time;
  }
  if (merged.volume_size <= 0 && remote_instance.volume_size > 0) {
    merged.volume_size = remote_instance.volume_size;
  }
  return merged;
}

bool EnsureAuditDomainCache(Database& db, const std::string& domain_code,
                            const std::string& domain_name, const std::string& current_user,
                            const std::string& status, const std::string& public_key,
                            const std::string& private_key, std::string& warning) {
  warning.clear();
  if (!HasMeaningfulText(domain_code)) {
    warning = "实例缺少所属安全域编号";
    return false;
  }

  auto existing = db.GetDomain(domain_code);
  Domain domain = existing ? *existing : Domain();
  domain.domain_code = domain_code;
  if (domain.name.empty() && HasMeaningfulText(domain_name)) {
    domain.name = domain_name;
  }
  if (domain.creator.empty() && HasMeaningfulText(current_user)) {
    domain.creator = current_user;
  }
  if (HasMeaningfulText(status) && (domain.status.empty() || domain.status == "未知")) {
    domain.status = status;
  }
  if (domain.public_key.empty() && HasMeaningfulText(public_key)) {
    domain.public_key = public_key;
  }
  if (domain.private_key.empty() && HasMeaningfulText(private_key)) {
    domain.private_key = private_key;
  }

  std::string now = utils::GetCurrentTimestamp();
  if (domain.created_at.empty()) {
    domain.created_at = now;
  }
  domain.updated_at = now;

  if (!db.UpsertDomainCache(domain)) {
    warning = "保存本地安全域缓存失败: " + domain_code;
    return false;
  }
  return true;
}

void WarmCreatorDomainsAndInstancesForAuditList(
    Database& db, api_client::Client& api, const std::string& token,
    const std::string& current_user, std::map<std::string, DomainInstance>& instance_cache) {
  auto list_result = api.ListDomains(token, 1, -1, 1);
  if (!list_result.ok) {
    std::string warning = "调用 /api/domain/list 失败，审核列表将使用最小安全域缓存";
    if (!list_result.error.empty()) {
      warning += ": " + list_result.error;
    }
    output::PrintWarning(warning);
    return;
  }

  for (const auto& remote : list_result.domains) {
    if (!HasMeaningfulText(remote.domain_code)) {
      continue;
    }

    auto existing = db.GetDomain(remote.domain_code);
    Domain domain = existing ? *existing : Domain();
    MergeCreatorDomainCacheFromListItem(&domain, remote, current_user);
    if (!db.UpsertDomainCache(domain)) {
      output::PrintWarning("保存本地安全域缓存失败: " + remote.domain_code);
    }

    auto instance_list_result = api.ListDomainInstances(token, remote.domain_code, 1, -1);
    if (!instance_list_result.ok) {
      std::string warning = "调用 /api/instance/list 失败(domainCode=" + remote.domain_code + ")";
      if (!instance_list_result.error.empty()) {
        warning += ": " + instance_list_result.error;
      }
      output::PrintWarning(warning);
      continue;
    }

    for (const auto& remote_instance : instance_list_result.instances) {
      if (!HasMeaningfulText(remote_instance.instance_code)) {
        output::PrintWarning("后端返回存在缺少 instanceCode 的实例记录，已跳过。");
        continue;
      }

      const DomainInstance* local_instance = nullptr;
      auto cache_it = instance_cache.find(remote_instance.instance_code);
      if (cache_it != instance_cache.end()) {
        local_instance = &cache_it->second;
      } else {
        auto local = db.GetDomainInstance(remote_instance.instance_code);
        if (local) {
          instance_cache[remote_instance.instance_code] = *local;
          local_instance = &instance_cache[remote_instance.instance_code];
        }
      }

      DomainInstance merged =
          MergeAuditInstanceFromBackend(local_instance, remote_instance, remote.domain_code);
      std::string warning;
      if (!PersistAuditInstanceCache(db, merged, current_user, remote_instance.instance_name,
                                     remote_instance.auth_user_id, remote.domain_name, warning)) {
        output::PrintWarning(warning);
        continue;
      }
      instance_cache[merged.instance_code] = merged;
    }
  }
}

bool PersistAuditInstanceCache(Database& db, DomainInstance& instance,
                               const std::string& current_user, const std::string& fallback_name,
                               const std::string& fallback_creator,
                               const std::string& fallback_domain_name, std::string& warning) {
  warning.clear();
  if (!HasMeaningfulText(instance.instance_code)) {
    warning = "实例缺少 instanceCode";
    return false;
  }
  if (!HasMeaningfulText(instance.domain_code)) {
    warning = "实例缺少所属安全域编号: " + instance.instance_code;
    return false;
  }

  if (instance.status.empty()) {
    instance.status = "未知";
  }
  if (instance.name.empty()) {
    instance.name = HasMeaningfulText(fallback_name) ? fallback_name : instance.instance_code;
  }
  if (instance.creator.empty()) {
    instance.creator = HasMeaningfulText(fallback_creator) ? fallback_creator : current_user;
  }
  if (instance.creator.empty()) {
    warning = "实例缺少创建者信息: " + instance.instance_code;
    return false;
  }
  if (instance.created_at.empty()) {
    instance.created_at = utils::GetCurrentTimestamp();
  }

  if (!EnsureAuditDomainCache(db, instance.domain_code, fallback_domain_name, current_user, "", "",
                              "", warning)) {
    return false;
  }
  if (!db.SaveDomainInstance(instance)) {
    warning = "保存本地实例缓存失败: " + instance.instance_code;
    return false;
  }
  return true;
}

bool NeedsAuditApplyInstanceDisplayHydration(const DomainInstance& instance) {
  return instance.name.empty() || instance.creator.empty();
}

bool EnsureDomainNotClosedForAudit(const Domain& detail, const std::string& action_text) {
  if (detail.status != "已关闭") {
    return true;
  }
  output::PrintError("安全域 \"" + detail.name + "\" 已关闭，处于只读状态，无法" + action_text);
  return false;
}

std::string FormatApplyFileItem(const FileItem& item) {
  if (!item.file_name.empty() && !item.file_path.empty()) {
    return item.file_name + " (" + item.file_path + ")";
  }
  if (!item.file_name.empty()) {
    return item.file_name;
  }
  if (!item.file_path.empty()) {
    return item.file_path;
  }
  return "-";
}

std::string DisplayFileName(const FileItem& item) {
  if (!item.file_name.empty()) {
    return item.file_name;
  }
  if (!item.file_path.empty()) {
    return utils::GetFileName(item.file_path);
  }
  return "-";
}

const FileItem* FindFileItemByCode(const std::vector<FileItem>& items,
                                   const std::string& file_code) {
  for (const auto& item : items) {
    if (item.file_code == file_code) {
      return &item;
    }
  }
  return nullptr;
}

FileItem* FindFileItemByCode(std::vector<FileItem>& items, const std::string& file_code) {
  for (auto& item : items) {
    if (item.file_code == file_code) {
      return &item;
    }
  }
  return nullptr;
}

void BuildSyncedApplyFileItems(
    const Audit* existing_request, const DomainInstance& instance, int apply_type,
    const std::vector<api_client::Client::InstanceApplyFileListItem>& remote_files,
    std::vector<FileItem>& file_items, long long& total_file_size, std::string& reject_reason) {
  std::map<std::string, const FileItem*> local_by_code;
  if (existing_request) {
    for (const auto& item : existing_request->file_items) {
      if (!item.file_code.empty()) {
        local_by_code[item.file_code] = &item;
      }
    }
  }

  file_items.clear();
  file_items.reserve(remote_files.size());
  total_file_size = 0;
  reject_reason.clear();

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
    }

    if (apply_type == 2 && item.file_path.empty()) {
      item.file_path = BuildAuditFilePath(instance, remote_file.file_name);
    }
    if (!remote_file.approve_sign.empty() && !IsNullLiteral(remote_file.approve_sign)) {
      item.approve_sig = remote_file.approve_sign;
    }
    if (apply_type == 2) {
      item.status = export_audit_utils::FileStatusFromBackend(remote_file.is_approved);
    }

    file_items.push_back(item);

    if (reject_reason.empty() && !remote_file.reject_reason.empty() &&
        !IsNullLiteral(remote_file.reject_reason)) {
      reject_reason = remote_file.reject_reason;
    }
  }

  if (apply_type == 2) {
    export_audit_utils::EnsurePendingFileStatuses(file_items);
  }
}

void BuildAuditFileItemsFromListAudit(
    const Audit* existing_request, const DomainInstance& instance, int apply_type,
    const std::vector<api_client::Client::InstanceApplyAuditListItem>& remote_items,
    std::vector<FileItem>& file_items, long long& total_file_size) {
  std::map<std::string, const FileItem*> local_by_code;
  if (existing_request) {
    for (const auto& item : existing_request->file_items) {
      if (!item.file_code.empty()) {
        local_by_code[item.file_code] = &item;
      }
    }
  }

  file_items.clear();
  file_items.reserve(remote_items.size());
  total_file_size = 0;

  for (const auto& remote_item : remote_items) {
    if (remote_item.file_code.empty() && remote_item.file_name.empty() &&
        remote_item.file_size <= 0) {
      continue;
    }

    FileItem item;
    item.file_code = remote_item.file_code;
    item.file_name = remote_item.file_name;
    item.file_size = remote_item.file_size;
    total_file_size += remote_item.file_size;

    auto local_it = local_by_code.find(remote_item.file_code);
    if (local_it != local_by_code.end()) {
      const auto& local_item = *local_it->second;
      item.file_path = local_item.file_path;
      item.file_hash = local_item.file_hash;
      item.approve_sig = local_item.approve_sig;
      item.status = local_item.status;
    }

    if (apply_type == 2) {
      if (item.file_path.empty()) {
        item.file_path = BuildAuditFilePath(instance, remote_item.file_name);
      }
      item.status = export_audit_utils::FileStatusFromBackend(remote_item.is_approved);
    }

    file_items.push_back(item);
  }

  if (file_items.empty() && existing_request) {
    file_items = existing_request->file_items;
    total_file_size = existing_request->total_file_size;
  }

  if (apply_type == 2) {
    export_audit_utils::EnsurePendingFileStatuses(file_items);
  }
}

bool NeedsInstanceHydration(const DomainInstance& instance, bool require_volume_size) {
  if (instance.name.empty() || instance.creator.empty() || instance.created_at.empty() ||
      instance.status.empty()) {
    return true;
  }
  return require_volume_size && instance.volume_size <= 0;
}

bool HydrateInstanceFromBackendIfNeeded(Database& db, api_client::Client& api,
                                        const std::string& token, DomainInstance& instance,
                                        bool require_volume_size, const std::string& current_user,
                                        std::string& error) {
  error.clear();
  if (!NeedsInstanceHydration(instance, require_volume_size)) {
    return true;
  }
  if (token.empty()) {
    error = "未获取到token，无法调用 /api/instance/detail";
    return false;
  }

  auto detail_result = api.DetailDomainInstance(token, instance.instance_code);
  if (!detail_result.ok) {
    error = "调用 /api/instance/detail 失败(instanceCode=" + instance.instance_code + ")";
    if (!detail_result.error.empty()) {
      error += ": " + detail_result.error;
    }
    return false;
  }

  DomainInstance merged = instance;
  if (detail_result.instance.instance_status >= 0) {
    merged.status = InstanceStatusFromBackend(detail_result.instance.instance_status);
  }
  if (HasMeaningfulText(detail_result.instance.instance_name)) {
    merged.name = detail_result.instance.instance_name;
  }

  std::string creator = ChooseCreator(detail_result.instance.auth_user_id, merged.creator);
  if (HasMeaningfulText(creator)) {
    merged.creator = creator;
  }
  if (HasMeaningfulText(detail_result.instance.create_time)) {
    merged.created_at = detail_result.instance.create_time;
  }
  if (detail_result.instance.volume_size > 0) {
    merged.volume_size = detail_result.instance.volume_size;
  }
  if (HasMeaningfulText(detail_result.extra)) {
    merged.extra = detail_result.extra;
  }

  if (HasMeaningfulText(detail_result.instance.domain_code)) {
    merged.domain_code = detail_result.instance.domain_code;
  }

  if (merged.domain_code.empty()) {
    std::unique_ptr<Domain> domain;
    if (HasMeaningfulText(detail_result.instance.domain_code)) {
      domain = db.FindDomainByIdentifier(detail_result.instance.domain_code);
    }
    if (!domain && HasMeaningfulText(detail_result.instance.domain_name)) {
      domain = db.FindDomainByIdentifier(detail_result.instance.domain_name);
    }
    if (domain) {
      merged.domain_code = domain->domain_code;
    }
  }

  if (!HasMeaningfulText(merged.domain_code)) {
    instance = merged;
    return true;
  }

  std::string warning;
  if (!PersistAuditInstanceCache(db, merged, current_user, detail_result.instance.instance_name,
                                 detail_result.instance.auth_user_id,
                                 detail_result.instance.domain_name, warning)) {
    error = warning;
    return false;
  }

  instance = merged;
  return true;
}

bool NeedsApplyAuditFileHydration(const Audit& audit, const std::string& file_code,
                                  bool require_hash) {
  if (audit.file_items.empty()) {
    return true;
  }

  if (!file_code.empty()) {
    const FileItem* target_item = FindFileItemByCode(audit.file_items, file_code);
    if (!target_item) {
      return true;
    }
    if (target_item->file_name.empty() && target_item->file_path.empty()) {
      return true;
    }
    return require_hash && target_item->file_hash.empty();
  }

  for (const auto& item : audit.file_items) {
    if (item.file_code.empty()) {
      return true;
    }
    if (require_hash && item.file_hash.empty()) {
      return true;
    }
  }
  return false;
}

bool HydrateApplyAuditFilesFromBackendIfNeeded(Database& db, api_client::Client& api,
                                               const std::string& token, Audit& audit,
                                               const DomainInstance& instance,
                                               const std::string& file_code, bool require_hash,
                                               std::string& error) {
  error.clear();
  if (!NeedsApplyAuditFileHydration(audit, file_code, require_hash)) {
    return true;
  }
  if (token.empty()) {
    error = "未获取到token，无法调用 /api/instanceApply/files";
    return false;
  }

  auto files_result = api.ListInstanceApplyFiles(token, audit.apply_code, 1, -1);
  if (!files_result.ok) {
    error = "调用 /api/instanceApply/files 失败(applyCode=" + audit.apply_code + ")";
    if (!files_result.error.empty()) {
      error += ": " + files_result.error;
    }
    return false;
  }

  std::vector<FileItem> file_items;
  long long total_file_size = 0;
  std::string reject_reason;
  BuildSyncedApplyFileItems(&audit, instance, audit.apply_type, files_result.items, file_items,
                            total_file_size, reject_reason);

  audit.file_items = file_items;
  audit.file_count = static_cast<int>(file_items.size());
  audit.total_file_size = total_file_size;
  if (audit.apply_type == 2) {
    audit.status = export_audit_utils::AggregateApplyStatus(audit.file_items);
  } else {
    audit.status = AggregateWhitelistApplyStatus(AggregateWhitelistApplyState(files_result.items));
  }
  if (HasMeaningfulText(reject_reason)) {
    audit.reason = reject_reason;
  }

  if (!db.CreateAudit(audit)) {
    error = "保存本地" + ApplyAuditLabel(audit.apply_type) + "失败: " + audit.apply_code;
    return false;
  }

  return true;
}

int LoadApplyAuditContext(Database& db, const std::string& apply_code, int expected_apply_type,
                          const std::string& permission_action, ApplyAuditContext& ctx) {
  ctx.current_user = auth_commands::GetCurrentUser();
  ctx.request = db.GetAuditByApplyCode(apply_code);
  if (!ctx.request) {
    output::PrintError("未找到" + ApplyAuditLabel(expected_apply_type) + ": " + apply_code);
    return 5;
  }
  if (ctx.request->apply_type != expected_apply_type) {
    output::PrintError("申请 \"" + apply_code + "\" 属于" +
                       ApplyAuditLabel(ctx.request->apply_type) + "，不能按" +
                       ApplyAuditLabel(expected_apply_type) + "处理");
    return 7;
  }

  ctx.instance = db.GetDomainInstance(ctx.request->instance_code);
  if (!ctx.instance) {
    output::PrintError("无法获取实例信息");
    return 5;
  }

  ctx.domain_detail = db.GetDomain(ctx.instance->domain_code);
  if (!ctx.domain_detail || ctx.domain_detail->creator != ctx.current_user) {
    output::PrintError("只有安全域创建者才能" + permission_action +
                       ApplyAuditLabel(expected_apply_type));
    return 4;
  }

  return 0;
}

int ShowApplyDetailCommon(const CommandOptions& options, int expected_apply_type) {
  std::string apply_code = options.GetPositionalArg(0);
  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  ApplyAuditContext ctx;
  int rc = LoadApplyAuditContext(db, apply_code, expected_apply_type, "查看", ctx);
  if (rc != 0) {
    return rc;
  }

  auto& api = api_client::Client::Instance();
  if (api.Enabled() && ctx.request->file_items.empty()) {
    auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    std::string hydrate_error;
    if (!HydrateApplyAuditFilesFromBackendIfNeeded(db, api, token, *ctx.request, *ctx.instance, "",
                                                   false, hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
  }

  std::cout << std::endl;
  std::cout << ApplyAuditLabel(expected_apply_type) << "详情" << std::endl;

  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", ctx.request->apply_code},
      {"状态", ctx.request->status},
      {"申请方", ResolveDisplayName(db, ctx.request->applicant.empty() ? ctx.instance->creator
                                                                       : ctx.request->applicant)},
      {"申请时间", ctx.request->apply_time},
      {"文件数量", std::to_string(ctx.request->file_count)},
      {"文件大小", output::FormatFileSize(ctx.request->total_file_size)},
      {ApplyAuditReasonLabel(expected_apply_type), DisplayNullableText(ctx.request->reason)}};
  output::PrintDetailBox("申请详情", items);

  std::cout << std::endl << ApplyAuditFilesTitle(expected_apply_type) << std::endl;
  if (ctx.request->file_items.empty()) {
    output::PrintInfo("暂无文件项。");
    return 0;
  }

  for (size_t i = 0; i < ctx.request->file_items.size(); ++i) {
    std::cout << "  " << (i + 1) << ". " << FormatApplyFileItem(ctx.request->file_items[i])
              << std::endl;
  }

  return 0;
}

int AuditApplyCommon(const CommandOptions& options, int expected_apply_type) {
  std::string apply_code = options.GetPositionalArg(0);
  std::string action = options.GetOption("action");

  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return 2;
  }
  if (action.empty()) {
    output::PrintError("请提供审核操作 (--action): approve 或 reject");
    return 2;
  }
  if (action != "approve" && action != "reject") {
    output::PrintError("审核操作必须是 'approve' 或 'reject'");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  ApplyAuditContext ctx;
  int rc = LoadApplyAuditContext(db, apply_code, expected_apply_type, "审核", ctx);
  if (rc != 0) {
    return rc;
  }
  if (!EnsureDomainNotClosedForAudit(*ctx.domain_detail,
                                     ApplyAuditReadOnlyAction(expected_apply_type))) {
    return 7;
  }

  std::string request_apply_code = ctx.request->apply_code;
  if (ctx.request->status != "待审核") {
    output::PrintError(ApplyAuditLabel(expected_apply_type) + " \"" + request_apply_code +
                       "\" 状态为 \"" + ctx.request->status + "\"，无法审核");
    return 7;
  }

  std::string new_status = (action == "approve") ? "已授权" : "已拒绝";

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string token;
    auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    int is_approved = (action == "approve") ? 1 : 2;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instanceApply/approve");
      return 1;
    }
    std::string hydrate_error;
    if (!HydrateApplyAuditFilesFromBackendIfNeeded(db, api, token, *ctx.request, *ctx.instance, "",
                                                   action == "approve", hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
    if (ctx.request->file_items.empty()) {
      output::PrintError("未获取到" + ApplyAuditLabel(expected_apply_type) +
                         "文件列表，无法调用 /api/instanceApply/approve");
      return 1;
    }
    std::string domain_private_key_hex;
    if (is_approved == 1) {
      std::string decrypt_error;
      if (!services::DomainKeyService(db, api).ResolveStoredDomainPrivateKeyHex(
              token, *ctx.domain_detail, domain_private_key_hex, decrypt_error)) {
        output::PrintError("解密安全域私钥失败: " + decrypt_error);
        return 1;
      }
    }
    for (const auto& item : ctx.request->file_items) {
      if (item.file_code.empty()) {
        output::PrintError(ApplyAuditLabel(expected_apply_type) +
                           "中存在空的fileCode，无法调用 /api/instanceApply/approve");
        return 1;
      }
      if (is_approved == 1 && item.file_hash.empty()) {
        output::PrintError(ApplyAuditLabel(expected_apply_type) +
                           "中存在缺少 file_hash 的文件，无法调用 /api/instanceApply/approve"
                           "(fileCode=" +
                           item.file_code + ")");
        return 1;
      }

      std::string approve_sign;
      if (is_approved == 1) {
        std::string sign_error;
        if (!encrypt_utils::BuildApproveSign(domain_private_key_hex, item.file_hash, approve_sign,
                                             sign_error)) {
          output::PrintError("生成 approveSign 失败(fileCode=" + item.file_code +
                             "): " + sign_error);
          return 1;
        }
      }

      if (!api.ApproveInstanceApply(token, request_apply_code, item.file_code, is_approved,
                                    approve_sign, "", &backend_result)) {
        if (PrintAccountArrearsBlock(backend_result)) {
          return 1;
        }
        output::PrintError("调用后端接口失败: 审核" + ApplyAuditLabel(expected_apply_type) +
                           "(fileCode=" + item.file_code + ")");
        return 1;
      }
    }
  }

  if (!db.UpdateAuditStatusByApplyCode(ctx.request->apply_code, new_status)) {
    output::PrintError("审核操作失败");
    return 1;
  }

  std::cout << std::endl;
  if (action == "approve") {
    output::PrintSuccess(ApplyAuditLabel(expected_apply_type) + "已通过！");
    std::cout << std::endl;
    std::cout << "申请编号 \"" << request_apply_code << "\" 状态已更新为: 已授权" << std::endl;
    if (expected_apply_type == 2) {
      std::cout << "申请者 \"" << ResolveDisplayName(db, ctx.instance->creator)
                << "\" 现在可以导出相关文件。" << std::endl;
    }
  } else {
    output::PrintSuccess(ApplyAuditLabel(expected_apply_type) + "已拒绝。");
    std::cout << std::endl;
    std::cout << "申请编号 \"" << request_apply_code << "\" 状态已更新为: 已拒绝" << std::endl;
  }

  return 0;
}

bool SyncPendingInstancesFromAuditApi(Database& db, api_client::Client& api,
                                      const std::string& token, const std::string& current_user,
                                      std::map<std::string, DomainInstance>& instance_cache,
                                      std::string& error) {
  error.clear();

  auto list_result = api.ListAuditDomainInstances(token, 1, -1, "");
  if (!list_result.ok) {
    error = "调用 /api/instance/listAudit 失败";
    if (!list_result.error.empty()) {
      error += ": " + list_result.error;
    }
    return false;
  }

  for (const auto& remote : list_result.instances) {
    if (remote.instance_code.empty()) {
      continue;
    }

    std::string remote_status = InstanceStatusFromBackend(remote.instance_status);
    const DomainInstance* local_instance = nullptr;
    auto cache_it = instance_cache.find(remote.instance_code);
    if (cache_it != instance_cache.end()) {
      local_instance = &cache_it->second;
    } else {
      auto local = db.GetDomainInstance(remote.instance_code);
      if (local) {
        instance_cache[remote.instance_code] = *local;
        local_instance = &instance_cache[remote.instance_code];
      }
    }

    DomainInstance instance = local_instance ? *local_instance : DomainInstance();
    instance.instance_code = remote.instance_code;
    if (instance.domain_code.empty() && HasMeaningfulText(remote.domain_code)) {
      instance.domain_code = remote.domain_code;
    }
    if (!remote_status.empty()) {
      instance.status = remote_status;
    }
    if (instance.name.empty() && HasMeaningfulText(remote.instance_name)) {
      instance.name = remote.instance_name;
    }
    if (instance.creator.empty()) {
      instance.creator = ChooseCreator(remote.auth_user_id, "");
    }
    if (instance.created_at.empty() && HasMeaningfulText(remote.create_time)) {
      instance.created_at = remote.create_time;
    }
    if (instance.volume_size <= 0 && remote.volume_size > 0) {
      instance.volume_size = remote.volume_size;
    }

    std::string warning;
    if (!EnsureAuditDomainCache(db, instance.domain_code, remote.domain_name, current_user, "", "",
                                "", warning)) {
      output::PrintWarning(warning);
      continue;
    }

    if (!PersistAuditInstanceCache(db, instance, current_user, remote.instance_name,
                                   remote.auth_user_id, remote.domain_name, warning)) {
      output::PrintWarning(warning);
      continue;
    }
    instance_cache[instance.instance_code] = instance;
  }

  return true;
}

bool SyncPendingApplyAuditsFromAuditApi(Database& db, api_client::Client& api,
                                        const std::string& token, int apply_type,
                                        const std::string& apply_label,
                                        const std::string& current_user,
                                        std::map<std::string, DomainInstance>& instance_cache,
                                        std::set<std::string>& detail_attempted_instance_codes,
                                        std::set<std::string>& warned_instance_codes,
                                        std::string& error) {
  error.clear();

  auto list_result = api.ListAuditInstanceApplies(token, apply_type, 1, -1, "");
  if (!list_result.ok) {
    error = "调用 /api/instanceApply/listAudit 失败";
    if (!list_result.error.empty()) {
      error += ": " + list_result.error;
    }
    return false;
  }

  struct ApplyAuditGroup {
    std::string apply_code;
    std::string instance_code;
    std::string instance_name;
    std::string auth_user_id;
    std::string apply_time;
    std::vector<api_client::Client::InstanceApplyAuditListItem> items;
  };

  std::vector<ApplyAuditGroup> grouped_items;
  std::map<std::string, size_t> group_index_by_apply_code;
  for (const auto& item : list_result.items) {
    if (item.apply_code.empty()) {
      continue;
    }
    auto it = group_index_by_apply_code.find(item.apply_code);
    if (it == group_index_by_apply_code.end()) {
      group_index_by_apply_code[item.apply_code] = grouped_items.size();
      grouped_items.push_back({item.apply_code,
                               item.instance_code,
                               item.instance_name,
                               item.auth_user_id,
                               item.apply_time,
                               {}});
      it = group_index_by_apply_code.find(item.apply_code);
    }
    grouped_items[it->second].items.push_back(item);
  }

  for (const auto& grouped : grouped_items) {
    auto local_audit = db.GetAuditByApplyCode(grouped.apply_code);
    auto cache_it = instance_cache.find(grouped.instance_code);
    if (cache_it == instance_cache.end()) {
      auto local_instance = db.GetDomainInstance(grouped.instance_code);
      if (local_instance) {
        instance_cache[grouped.instance_code] = *local_instance;
        cache_it = instance_cache.find(grouped.instance_code);
      }
    }

    DomainInstance instance =
        cache_it != instance_cache.end() ? cache_it->second : DomainInstance();
    instance.instance_code = grouped.instance_code;
    if (instance.name.empty() && HasMeaningfulText(grouped.instance_name)) {
      instance.name = grouped.instance_name;
    }
    if (instance.creator.empty() && HasMeaningfulText(grouped.auth_user_id)) {
      instance.creator = grouped.auth_user_id;
    }
    if (instance.status.empty()) {
      instance.status = "未知";
    }

    if (NeedsAuditApplyInstanceDisplayHydration(instance) &&
        detail_attempted_instance_codes.insert(grouped.instance_code).second) {
      std::string hydrate_error;
      if (!HydrateInstanceFromBackendIfNeeded(db, api, token, instance, false, current_user,
                                              hydrate_error)) {
        output::PrintWarning("获取实例详情失败，使用已有实例信息继续同步" + apply_label + ": " +
                             grouped.instance_code + " (" + hydrate_error + ")");
      }
    }
    instance_cache[grouped.instance_code] = instance;

    if (!HasMeaningfulText(instance.domain_code)) {
      if (warned_instance_codes.insert(grouped.instance_code).second) {
        output::PrintWarning("未找到本地实例所属安全域，跳过同步" + apply_label + ": " +
                             grouped.instance_code + " (实例缺少所属安全域编号)");
      }
      continue;
    }

    std::string warning;
    if (!PersistAuditInstanceCache(db, instance, current_user, grouped.instance_name,
                                   grouped.auth_user_id, "", warning)) {
      if (warned_instance_codes.insert(grouped.instance_code).second) {
        output::PrintWarning(warning);
      }
    } else {
      instance_cache[grouped.instance_code] = instance;
    }

    std::vector<FileItem> file_items;
    long long total_file_size = 0;
    BuildAuditFileItemsFromListAudit(local_audit.get(), instance, apply_type, grouped.items,
                                     file_items, total_file_size);

    Audit audit;
    audit.apply_code = grouped.apply_code;
    audit.apply_type = apply_type;
    audit.instance_code = grouped.instance_code;
    audit.domain_code = instance.domain_code;
    audit.applicant = ChooseApplicant(grouped.auth_user_id,
                                      local_audit ? local_audit->applicant : instance.creator);
    audit.file_count = static_cast<int>(file_items.size());
    audit.total_file_size = total_file_size;
    audit.status = (apply_type == 2)
                       ? export_audit_utils::AggregateApplyStatus(file_items)
                       : AggregateWhitelistApplyStatus(AggregateWhitelistApplyState(grouped.items));
    audit.apply_time = grouped.apply_time;
    if (local_audit && HasMeaningfulText(local_audit->reason)) {
      audit.reason = local_audit->reason;
    }
    audit.file_items = file_items;

    if (!db.CreateAudit(audit)) {
      output::PrintWarning("保存本地" + apply_label + "失败: " + grouped.apply_code);
    }
  }

  return true;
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

}  // namespace audit_commands
