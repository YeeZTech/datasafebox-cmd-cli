#include "audit_commands.h"

#include <cerrno>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

#include <core/byte.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "auth_commands.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "trammel_dev.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace {
const char* k_trammel_domain_id_key = "trammel_domain_id";

bool ResolveStoredDomainPrivateKeyHex(api_client::Client& api, const std::string& token,
                                      const Domain& domain, std::string& private_key_hex,
                                      std::string& error);

std::string InstanceStatusFromBackend(int status) {
  switch (status) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    case 3:
      return "运行中";
    case 4:
      return "已结束";
    case 5:
      return "已关闭";
    default:
      return "未知";
  }
}

std::string ExportApplyStatusFromBackend(int is_approved) {
  switch (is_approved) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    default:
      return "未知";
  }
}

bool IsNullLiteral(const std::string& value) { return value == "null"; }

bool HasMeaningfulText(const std::string& value) { return !value.empty() && !IsNullLiteral(value); }

std::string DisplayNullableText(const std::string& value) {
  return (value.empty() || IsNullLiteral(value)) ? "-" : value;
}

std::string BuildAuditFilePath(const DomainInstance& instance, const std::string& file_name) {
  if (instance.disk_partition.empty() || file_name.empty()) {
    return file_name;
  }
  std::string path = instance.disk_partition;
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

bool EnsureDomainNotClosedForAudit(const Domain& detail, const std::string& action_text) {
  if (detail.status != "已关闭") {
    return true;
  }
  output::PrintError("安全域 \"" + detail.name + "\" 已关闭，处于只读状态，无法" + action_text);
  return false;
}

bool PrintAccountArrearsBlock(const api_client::Client::BackendResultMeta& backend_result) {
  if (!backend_result.IsAccountArrearsBlock()) {
    return false;
  }
  output::PrintError(backend_result.result_desc.empty() ? "账号欠费停服，操作受限"
                                                        : backend_result.result_desc);
  return true;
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

std::string ResolveDisplayName(Database& db, const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return "-";
  }
  std::string display_name = db.ResolveUserDisplayName(auth_user_id);
  return display_name.empty() ? auth_user_id : display_name;
}

std::string ChooseCreator(const std::string& auth_user_id, const std::string& fallback) {
  if (HasMeaningfulText(auth_user_id)) {
    return auth_user_id;
  }
  return fallback;
}

std::string ChooseApplicant(const std::string& auth_user_id, const std::string& fallback) {
  if (HasMeaningfulText(auth_user_id)) {
    return auth_user_id;
  }
  return fallback;
}

std::string AggregateWhitelistApplyStatus(int aggregated_status) {
  switch (aggregated_status) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    default:
      return "待审核";
  }
}

template <typename BackendItem>
int AggregateWhitelistApplyState(const std::vector<BackendItem>& items) {
  int aggregated_status = -1;
  for (const auto& item : items) {
    if (aggregated_status < 0) {
      aggregated_status = item.is_approved;
    } else if (aggregated_status == 0 || item.is_approved == 0) {
      aggregated_status = 0;
    } else if (aggregated_status == 2 || item.is_approved == 2) {
      aggregated_status = 2;
    } else {
      aggregated_status = 1;
    }
  }
  return aggregated_status;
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
                                        bool require_volume_size, std::string& error) {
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

  if (!db.SaveDomainInstance(merged)) {
    error = "保存本地实例缓存失败: " + instance.instance_code;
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

struct ApplyAuditContext {
  std::unique_ptr<Audit> request;
  std::unique_ptr<DomainInstance> instance;
  std::unique_ptr<Domain> domain_detail;
  std::string current_user;
};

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
      if (!ResolveStoredDomainPrivateKeyHex(api, token, *ctx.domain_detail, domain_private_key_hex,
                                            decrypt_error)) {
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
                                      const std::string& token, std::string& error) {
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
    auto local = db.GetDomainInstance(remote.instance_code);
    DomainInstance instance = local ? *local : DomainInstance();
    instance.instance_code = remote.instance_code;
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

    std::unique_ptr<Domain> domain;
    if (instance.domain_code.empty() && !remote.domain_code.empty()) {
      domain = db.FindDomainByIdentifier(remote.domain_code);
    }
    if (instance.domain_code.empty() && !domain && !remote.domain_name.empty()) {
      domain = db.FindDomainByIdentifier(remote.domain_name);
    }
    if (instance.domain_code.empty() && domain) {
      instance.domain_code = domain->domain_code;
    }

    if (!db.SaveDomainInstance(instance)) {
      error = "保存本地实例缓存失败: " + remote.instance_code;
      return false;
    }
  }

  return true;
}

bool SyncPendingApplyAuditsFromAuditApi(Database& db, api_client::Client& api,
                                        const std::string& token, int apply_type,
                                        const std::string& apply_label, std::string& error) {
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

    auto instance = db.GetDomainInstance(grouped.instance_code);
    if (!instance) {
      output::PrintWarning("未找到本地实例，跳过同步" + apply_label + ": " + grouped.instance_code);
      continue;
    }
    if (instance->domain_code.empty()) {
      output::PrintWarning("本地实例缺少所属安全域编号，跳过同步" + apply_label + ": " +
                           grouped.instance_code);
      continue;
    }

    std::vector<FileItem> file_items;
    long long total_file_size = 0;
    BuildAuditFileItemsFromListAudit(local_audit.get(), *instance, apply_type, grouped.items,
                                     file_items, total_file_size);

    Audit audit;
    audit.apply_code = grouped.apply_code;
    audit.apply_type = apply_type;
    audit.instance_code = grouped.instance_code;
    audit.domain_code = instance->domain_code;
    audit.applicant = ChooseApplicant(grouped.auth_user_id,
                                      local_audit ? local_audit->applicant : instance->creator);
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
      error = "保存本地" + apply_label + "失败: " + grouped.apply_code;
      return false;
    }
  }

  return true;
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
  try {
    return std::stoi(it->second);
  } catch (...) {
    return 0;
  }
}

int HexNibble(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

bool ParseSha256Hex(const std::string& hex, unsigned char out[TRAMMEL_HASH_LEN]) {
  if (hex.size() != TRAMMEL_HASH_LEN * 2) {
    return false;
  }
  for (size_t i = 0; i < TRAMMEL_HASH_LEN; ++i) {
    int hi = HexNibble(hex[i * 2]);
    int lo = HexNibble(hex[i * 2 + 1]);
    if (hi < 0 || lo < 0) {
      return false;
    }
    out[i] = static_cast<unsigned char>((hi << 4) | lo);
  }
  return true;
}

bool AddProcWhitelistByIoctl(int domain_id, const std::string& path, const std::string& hash_hex,
                             std::string& error) {
  if (domain_id <= 0) {
    error = "内核domain_id无效";
    return false;
  }
  if (path.empty() || path.size() >= TRAMMEL_PATH_MAX) {
    error = "白名单路径为空或过长";
    return false;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes)) {
    error = "文件hash格式无效";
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

bool AddFileWhitelistByIoctl(const std::string& path, const std::string& hash_hex,
                             std::string& error) {
  if (path.empty() || path.size() >= TRAMMEL_PATH_MAX) {
    error = "白名单路径为空或过长";
    return false;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes)) {
    error = "文件hash格式无效";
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

bool ApproveWhitelistToKernel(const DomainInstance& instance, const Audit& request,
                              std::string& error) {
  int domain_id = ParseTrammelDomainId(instance.extra);
  if (domain_id <= 0) {
    error = "未找到实例关联的内核domain_id，请先确保实例已启动";
    return false;
  }
  if (request.file_items.empty()) {
    error = "应用白名单申请不包含文件项";
    return false;
  }

  for (const auto& item : request.file_items) {
    if (item.file_path.empty()) {
      error = "应用白名单申请包含空路径";
      return false;
    }
    if (item.file_hash.empty()) {
      error = "应用白名单申请缺少文件hash: " + item.file_path;
      return false;
    }
    std::string ioctl_err;
    if (!AddProcWhitelistByIoctl(domain_id, item.file_path, item.file_hash, ioctl_err)) {
      error = ioctl_err + "，文件: " + item.file_path;
      return false;
    }
  }
  return true;
}

bool ApproveExportFilesToKernel(const Audit& request, std::string& error) {
  if (request.file_items.empty()) {
    error = "导出申请不包含文件项";
    return false;
  }

  for (const auto& item : request.file_items) {
    if (item.file_path.empty()) {
      error = "导出申请包含空路径";
      return false;
    }
    if (item.file_hash.empty()) {
      error = "导出申请缺少文件hash: " + item.file_path;
      return false;
    }
    std::string ioctl_err;
    if (!AddFileWhitelistByIoctl(item.file_path, item.file_hash, ioctl_err)) {
      error = ioctl_err + "，文件: " + item.file_path;
      return false;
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
}  // namespace

namespace audit_commands {

int Execute(const std::string& action, const CommandOptions& options) {
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  if (options.help) {
    PrintActionHelp(action);
    return 0;
  }

  if (!auth_commands::IsLoggedIn()) {
    output::PrintError("请先登录。使用 'dv auth login' 登录。");
    return 3;
  }

  if (action == "list") {
    return List(options);
  } else if (action == "instance-detail") {
    return InstanceDetail(options);
  } else if (action == "instance") {
    return AuditInstance(options);
  } else if (action == "whitelist-detail") {
    return WhitelistDetail(options);
  } else if (action == "whitelist") {
    return AuditWhitelist(options);
  } else if (action == "export-detail") {
    return ExportDetail(options);
  } else if (action == "export") {
    return AuditExport(options);
  } else {
    output::PrintError("未知操作: " + action);
    PrintHelp();
    return 2;
  }
}

int List(const CommandOptions& options) {
  std::string type_filter = options.GetOption("type", "all");
  std::string domain_id = options.GetOption("domain", "");

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用审核列表相关后端接口");
      return 1;
    }

    if (type_filter == "all" || type_filter == "instance" || type_filter == "export" ||
        type_filter == "whitelist") {
      std::string sync_error;
      if (!SyncPendingInstancesFromAuditApi(db, api, token, sync_error)) {
        output::PrintError(sync_error);
        return 1;
      }
    }

    if (type_filter == "all" || type_filter == "whitelist") {
      std::string sync_error;
      if (!SyncPendingApplyAuditsFromAuditApi(db, api, token, 1, "应用白名单申请", sync_error)) {
        output::PrintError(sync_error);
        return 1;
      }
    }

    if (type_filter == "all" || type_filter == "export") {
      std::string sync_error;
      if (!SyncPendingApplyAuditsFromAuditApi(db, api, token, 2, "文件导出申请", sync_error)) {
        output::PrintError(sync_error);
        return 1;
      }
    }
  }

  std::cout << std::endl;
  std::cout << "待审核列表" << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;

  // Instance audit list
  if (type_filter == "all" || type_filter == "instance") {
    auto pending_instances = db.GetPendingInstances(current_user);

    // Filter by domain if specified
    if (!domain_id.empty()) {
      auto domain = db.FindDomainByIdentifier(domain_id);
      if (domain) {
        std::vector<DomainInstance> filtered;
        for (const auto& inst : pending_instances) {
          if (inst.domain_code == domain->domain_code) {
            filtered.push_back(inst);
          }
        }
        pending_instances = filtered;
      }
    }

    output::PrintSectionHeader("实例化申请");
    std::cout << "(共 " << pending_instances.size() << " 个)" << std::endl;

    if (pending_instances.empty()) {
      output::PrintInfo("暂无待审核的实例化申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "实例编号", "实例名称", "申请者", "申请时间"});

      int idx = 1;
      for (const auto& inst : pending_instances) {
        table.AddRow({std::to_string(idx++), inst.instance_code, inst.name,
                      ResolveDisplayName(db, inst.creator), inst.created_at});
      }
      table.Print();
    }
  }

  // Process whitelist audit list
  if (type_filter == "all" || type_filter == "whitelist") {
    auto pending_whitelists = db.GetPendingApplyAuditsForCreator(current_user, 1);

    // Filter by domain if specified
    if (!domain_id.empty()) {
      auto domain = db.FindDomainByIdentifier(domain_id);
      if (domain) {
        std::vector<Audit> filtered;
        for (const auto& audit : pending_whitelists) {
          if (audit.domain_code == domain->domain_code) {
            filtered.push_back(audit);
          }
        }
        pending_whitelists = filtered;
      }
    }

    output::PrintSectionHeader("应用白名单申请");
    std::cout << "(共 " << pending_whitelists.size() << " 个)" << std::endl;

    if (pending_whitelists.empty()) {
      output::PrintInfo("暂无待审核的应用白名单申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "应用名称", "申请时间", "安全域实例名称"});

      int idx = 1;
      for (const auto& audit : pending_whitelists) {
        std::string app_name = "-";
        if (!audit.file_items.empty()) {
          const auto& main_item = audit.file_items.front();
          app_name =
              main_item.file_name.empty()
                  ? (main_item.file_path.empty() ? "-" : utils::GetFileName(main_item.file_path))
                  : main_item.file_name;
        }
        std::string instance_name = "-";
        auto instance = db.GetDomainInstance(audit.instance_code);
        if (instance && !instance->name.empty()) {
          instance_name = instance->name;
        }

        table.AddRow({std::to_string(idx++), audit.apply_code,
                      ResolveDisplayName(db, audit.applicant), app_name, audit.apply_time,
                      instance_name});
      }
      table.Print();
    }
  }

  // Export audit list
  if (type_filter == "all" || type_filter == "export") {
    auto pending_exports = db.GetPendingApplyAuditsForCreator(current_user, 2);

    // Filter by domain if specified
    if (!domain_id.empty()) {
      auto domain = db.FindDomainByIdentifier(domain_id);
      if (domain) {
        std::vector<Audit> filtered;
        for (const auto& exp : pending_exports) {
          if (exp.domain_code == domain->domain_code) {
            filtered.push_back(exp);
          }
        }
        pending_exports = filtered;
      }
    }

    output::PrintSectionHeader("文件导出申请");
    struct ExportAuditRow {
      std::string apply_code;
      std::string file_code;
      std::string applicant;
      std::string file_name;
      std::string file_size;
      std::string apply_time;
      std::string instance_name;
    };

    std::vector<ExportAuditRow> export_rows;
    for (const auto& exp : pending_exports) {
      std::string instance_name = "-";
      auto instance = db.GetDomainInstance(exp.instance_code);
      if (instance && !instance->name.empty()) {
        instance_name = instance->name;
      }

      for (const auto& item : exp.file_items) {
        if (!export_audit_utils::IsPendingFileStatus(item.status)) {
          continue;
        }
        export_rows.push_back({exp.apply_code, item.file_code.empty() ? "-" : item.file_code,
                               ResolveDisplayName(db, exp.applicant), DisplayFileName(item),
                               output::FormatFileSize(item.file_size), exp.apply_time,
                               instance_name});
      }
    }

    std::cout << "(共 " << export_rows.size() << " 个)" << std::endl;

    if (export_rows.empty()) {
      output::PrintInfo("暂无待审核的文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "文件编号", "申请方", "文件名称", "文件大小", "申请时间",
                        "安全域实例名称"});

      int idx = 1;
      for (const auto& row : export_rows) {
        table.AddRow({std::to_string(idx++), row.apply_code, row.file_code, row.applicant,
                      row.file_name, row.file_size, row.apply_time, row.instance_name});
      }
      table.Print();
    }
  }

  return 0;
}

int InstanceDetail(const CommandOptions& options) {
  std::string instance_code = options.GetPositionalArg(0);

  if (instance_code.empty()) {
    output::PrintError("请提供实例编号");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  auto instance = db.GetDomainInstance(instance_code);
  if (!instance) {
    output::PrintError("未找到实例: " + instance_code);
    return 5;
  }

  // Verify permission
  std::string current_user = auth_commands::GetCurrentUser();
  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail || domain_detail->creator != current_user) {
    output::PrintError("您没有权限查看此实例的审核详情");
    return 4;
  }

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    std::string hydrate_error;
    if (!HydrateInstanceFromBackendIfNeeded(db, api, token, *instance, true, hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
  }

  std::cout << std::endl;
  std::cout << "安全域实例化申请详情" << std::endl;

  double storage_gb = static_cast<double>(instance->volume_size) / (1024.0 * 1024.0 * 1024.0);
  std::ostringstream storage_ss;
  storage_ss.setf(std::ios::fixed);
  storage_ss << std::setprecision(2) << storage_gb << " GB";

  std::vector<std::pair<std::string, std::string>> items = {
      {"实例编号", instance->instance_code},
      {"实例名称", instance->name},
      {"状态", instance->status},
      {"申请者", ResolveDisplayName(db, instance->creator)},
      {"存储空间", storage_ss.str()},
      {"申请时间", instance->created_at}};
  output::PrintDetailBox("申请详情", items);

  return 0;
}

int AuditInstance(const CommandOptions& options) {
  std::string instance_id = options.GetPositionalArg(0);
  std::string action = options.GetOption("action");

  if (instance_id.empty()) {
    output::PrintError("请提供实例编号");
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

  auto instance = db.GetDomainInstance(instance_id);
  if (!instance) {
    output::PrintError("未找到实例: " + instance_id);
    return 5;
  }

  if (instance->status != "待审核") {
    output::PrintError("实例 \"" + instance->name + "\" 状态为 \"" + instance->status +
                       "\"，无法审核");
    return 7;
  }

  // Verify permission
  std::string current_user = auth_commands::GetCurrentUser();
  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail || domain_detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能审核实例化申请");
    return 4;
  }
  if (!EnsureDomainNotClosedForAudit(*domain_detail, "审核实例化申请")) {
    return 7;
  }

  std::string new_status = (action == "approve") ? "已授权" : "已拒绝";

  // Direct API call
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string token;
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    std::string instance_code = instance->instance_code;
    int is_approved = (action == "approve") ? 1 : 2;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instance/approve");
      return 1;
    }
    std::string hydrate_error;
    if (!HydrateInstanceFromBackendIfNeeded(db, api, token, *instance, false, hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }

    std::string encrypted_domain_pri_key;
    if (action == "approve") {
      if (!domain_detail) {
        output::PrintError("读取安全域信息失败");
        return 1;
      }

      std::string auth_user_id;
      std::string resolve_error;
      if (!ResolveDomainCreatorAuthUserId(*domain_detail, auth_user_id, resolve_error)) {
        output::PrintError("查询安全域创建者失败: " + resolve_error);
        return 1;
      }

      std::string domain_private_key_hex;
      std::string decrypt_error;
      if (!ResolveStoredDomainPrivateKeyHex(api, token, *domain_detail, domain_private_key_hex,
                                            decrypt_error)) {
        output::PrintError("解密安全域私钥失败: " + decrypt_error);
        return 1;
      }

      std::string encrypt_error;
      try {
        auto b_skey =
            ycrypto::hex_bytes(domain_private_key_hex.c_str(), domain_private_key_hex.size())
                .as<ycrypto::bytes>();
        if (!encrypt_utils::EncryptTextForAuthUserId(
                std::string(reinterpret_cast<const char*>(b_skey.data()), b_skey.size()),
                auth_user_id, encrypted_domain_pri_key, encrypt_error)) {
          output::PrintError("加密安全域私钥失败: " + encrypt_error);
          return 1;
        }
      } catch (const std::exception& e) {
        output::PrintError("解析安全域私钥失败: " + std::string(e.what()));
        return 1;
      }
    }

    if (!api.ApproveInstance(token, instance_code, is_approved, encrypted_domain_pri_key,
                             &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 审核实例");
      return 1;
    }
  }

  if (!db.UpdateInstanceStatusByCode(instance->instance_code, new_status)) {
    output::PrintError("审核操作失败");
    return 1;
  }

  std::cout << std::endl;
  if (action == "approve") {
    output::PrintSuccess("实例化申请已通过！");
    std::cout << std::endl;
    std::cout << "实例 \"" << instance->name << "\" 状态已更新为: 已授权" << std::endl;
    std::cout << "申请者 \"" << ResolveDisplayName(db, instance->creator)
              << "\" 现在可以启动该实例。" << std::endl;
  } else {
    output::PrintSuccess("实例化申请已拒绝。");
    std::cout << std::endl;
    std::cout << "实例 \"" << instance->name << "\" 状态已更新为: 已拒绝" << std::endl;
  }

  return 0;
}

int ExportDetail(const CommandOptions& options) {
  std::string apply_code = options.GetPositionalArg(0);
  std::string file_code = options.GetOption("file-code");

  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return 2;
  }
  if (file_code.empty()) {
    output::PrintError("请提供文件编号 (--file-code)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  ApplyAuditContext ctx;
  int rc = LoadApplyAuditContext(db, apply_code, 2, "查看", ctx);
  if (rc != 0) {
    return rc;
  }

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    std::string hydrate_error;
    if (!HydrateApplyAuditFilesFromBackendIfNeeded(db, api, token, *ctx.request, *ctx.instance,
                                                   file_code, false, hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
  }

  export_audit_utils::EnsurePendingFileStatuses(ctx.request->file_items);
  const FileItem* target_item = FindFileItemByCode(ctx.request->file_items, file_code);
  if (!target_item) {
    output::PrintError("文件导出申请 \"" + ctx.request->apply_code +
                       "\" 中未找到文件编号: " + file_code);
    return 5;
  }

  std::cout << std::endl;
  std::cout << "文件导出申请详情" << std::endl;

  std::vector<std::pair<std::string, std::string>> items = {
      {"申请编号", ctx.request->apply_code},
      {"文件编号", target_item->file_code.empty() ? "-" : target_item->file_code},
      {"状态", export_audit_utils::NormalizeFileStatus(target_item->status)},
      {"申请方", ResolveDisplayName(db, ctx.request->applicant.empty() ? ctx.instance->creator
                                                                       : ctx.request->applicant)},
      {"申请时间", ctx.request->apply_time},
      {"文件名称", DisplayFileName(*target_item)},
      {"文件大小", output::FormatFileSize(target_item->file_size)},
      {"导出原因", DisplayNullableText(ctx.request->reason)}};
  output::PrintDetailBox("申请详情", items);

  return 0;
}

int AuditExport(const CommandOptions& options) {
  std::string apply_code = options.GetPositionalArg(0);
  std::string file_code = options.GetOption("file-code");
  std::string action = options.GetOption("action");

  if (apply_code.empty()) {
    output::PrintError("请提供申请编号");
    return 2;
  }
  if (file_code.empty()) {
    output::PrintError("请提供文件编号 (--file-code)");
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
  int rc = LoadApplyAuditContext(db, apply_code, 2, "审核", ctx);
  if (rc != 0) {
    return rc;
  }
  if (!EnsureDomainNotClosedForAudit(*ctx.domain_detail, "审核文件导出申请")) {
    return 7;
  }
  if (ctx.request->status != "待审核") {
    output::PrintError("文件导出申请 \"" + ctx.request->apply_code + "\" 状态为 \"" +
                       ctx.request->status + "\"，无法审核");
    return 7;
  }

  export_audit_utils::EnsurePendingFileStatuses(ctx.request->file_items);
  FileItem* target_item = FindFileItemByCode(ctx.request->file_items, file_code);
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    std::string hydrate_error;
    if (!HydrateApplyAuditFilesFromBackendIfNeeded(db, api, token, *ctx.request, *ctx.instance,
                                                   file_code, action == "approve", hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
    target_item = FindFileItemByCode(ctx.request->file_items, file_code);
  }
  if (!target_item) {
    output::PrintError("文件导出申请 \"" + ctx.request->apply_code +
                       "\" 中未找到文件编号: " + file_code);
    return 5;
  }

  std::string current_file_status = export_audit_utils::NormalizeFileStatus(target_item->status);
  if (!export_audit_utils::IsPendingFileStatus(current_file_status)) {
    output::PrintError("文件编号 \"" + file_code + "\" 状态为 \"" + current_file_status +
                       "\"，无法审核");
    return 7;
  }
  if (target_item->file_hash.empty() && action == "approve") {
    output::PrintError("文件编号 \"" + file_code + "\" 缺少 file_hash，无法生成 approveSign");
    return 7;
  }

  auto current_user_info = db.GetUserByAuthUserId(ctx.current_user);
  std::string token = current_user_info ? current_user_info->token : "";
  std::string approve_sign;
  if (action == "approve") {
    std::string domain_private_key_hex;
    std::string decrypt_error;
    if (!ResolveStoredDomainPrivateKeyHex(api, token, *ctx.domain_detail, domain_private_key_hex,
                                          decrypt_error)) {
      output::PrintError("解密安全域私钥失败: " + decrypt_error);
      return 1;
    }

    std::string sign_error;
    if (!encrypt_utils::BuildApproveSign(domain_private_key_hex, target_item->file_hash,
                                         approve_sign, sign_error)) {
      output::PrintError("生成 approveSign 失败(fileCode=" + target_item->file_code +
                         "): " + sign_error);
      return 1;
    }
  }

  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instanceApply/approve");
      return 1;
    }

    int is_approved = (action == "approve") ? 1 : 2;
    if (!api.ApproveInstanceApply(token, ctx.request->apply_code, target_item->file_code,
                                  is_approved, approve_sign, "", &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 审核文件导出申请(fileCode=" + target_item->file_code +
                         ")");
      return 1;
    }
  }

  target_item->status = (action == "approve") ? "已授权" : "已拒绝";
  if (action == "approve") {
    target_item->approve_sig = approve_sign;
  } else {
    target_item->approve_sig.clear();
  }
  ctx.request->status = export_audit_utils::AggregateApplyStatus(ctx.request->file_items);

  if (!db.CreateAudit(*ctx.request)) {
    output::PrintError("审核操作失败");
    return 1;
  }

  std::cout << std::endl;
  if (action == "approve") {
    output::PrintSuccess("文件导出申请已通过！");
    std::cout << std::endl;
    std::cout << "申请编号 \"" << ctx.request->apply_code << "\" 文件编号 \"" << file_code
              << "\" 状态已更新为: 已授权" << std::endl;
  } else {
    output::PrintSuccess("文件导出申请已拒绝。");
    std::cout << std::endl;
    std::cout << "申请编号 \"" << ctx.request->apply_code << "\" 文件编号 \"" << file_code
              << "\" 状态已更新为: 已拒绝" << std::endl;
  }
  std::cout << "申请编号 \"" << ctx.request->apply_code
            << "\" 当前整体状态: " << ctx.request->status << std::endl;
  if (action == "approve" && ctx.request->status == "已授权") {
    std::cout << "申请者 \"" << ResolveDisplayName(db, ctx.instance->creator)
              << "\" 现在可以导出相关文件。" << std::endl;
  }

  return 0;
}

int WhitelistDetail(const CommandOptions& options) { return ShowApplyDetailCommon(options, 1); }

int AuditWhitelist(const CommandOptions& options) { return AuditApplyCommon(options, 1); }

void PrintHelp() {
  std::cout << "审核管理命令 (dv audit)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  std::cout << "  list            查看待审核列表" << std::endl;
  std::cout << "  instance-detail 查看实例化申请详情" << std::endl;
  std::cout << "  instance        审核实例化申请" << std::endl;
  std::cout << "  whitelist-detail 查看应用白名单申请详情" << std::endl;
  std::cout << "  whitelist      审核应用白名单申请" << std::endl;
  std::cout << "  export-detail   查看导出申请详情" << std::endl;
  std::cout << "  export          审核导出申请" << std::endl;
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  --type <类型>   审核类型: instance/whitelist/export/all (默认)" << std::endl;
  std::cout << "  --domain <安全域> 筛选指定安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "审核选项:" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝)" << std::endl;
  std::cout << "  --file-code <编号> 导出申请详情/审核时指定文件编号" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit list" << std::endl;
  std::cout << "  dv audit list --type instance" << std::endl;
  std::cout << "  dv audit instance-detail inst_12345" << std::endl;
  std::cout << "  dv audit instance inst_12345 --action approve" << std::endl;
  std::cout << "  dv audit whitelist-detail A17736720770637258" << std::endl;
  std::cout << "  dv audit whitelist A17736720770637258 --action approve" << std::endl;
  std::cout << "  dv audit export-detail A17735869339174558 --file-code F17735869339170001"
            << std::endl;
  std::cout << "  dv audit export A17735869339174558 --file-code F17735869339170001 --action reject"
            << std::endl;
}

void PrintActionHelp(const std::string& action) {
  if (action == "list") {
    std::cout << "查看待审核列表 (dv audit list)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv audit list [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --type <类型>     审核类型: instance/whitelist/export/all "
                 "(默认: all)"
              << std::endl;
    std::cout << "  --domain <安全域> 筛选指定安全域" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv audit list" << std::endl;
    std::cout << "  dv audit list --type instance" << std::endl;
    std::cout << "  dv audit list --domain \"研发数据域\"" << std::endl;
  } else if (action == "instance-detail") {
    std::cout << "查看实例化申请详情 (dv audit instance-detail)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv audit instance-detail <实例编号>" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv audit instance-detail I17726096359687372" << std::endl;
  } else if (action == "instance") {
    std::cout << "审核实例化申请 (dv audit instance)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv audit instance <实例编号> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv audit instance inst_12345 --action approve" << std::endl;
    std::cout << "  dv audit instance inst_12345 --action reject" << std::endl;
  } else if (action == "whitelist-detail") {
    std::cout << "查看应用白名单申请详情 (dv audit whitelist-detail)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv audit whitelist-detail <申请编号>" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv audit whitelist-detail A17736720770637258" << std::endl;
  } else if (action == "whitelist") {
    std::cout << "审核应用白名单申请 (dv audit whitelist)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv audit whitelist <申请编号> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv audit whitelist A17736720770637258 --action approve" << std::endl;
    std::cout << "  dv audit whitelist A17736720770637258 --action reject" << std::endl;
  } else if (action == "export-detail") {
    std::cout << "查看导出申请详情 (dv audit export-detail)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv audit export-detail <申请编号> --file-code <文件编号>" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --file-code <文件编号>  指定要查看的文件编号 (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv audit export-detail A17735869339174558 --file-code F17735869339170001"
              << std::endl;
  } else if (action == "export") {
    std::cout << "审核导出申请 (dv audit export)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv audit export <申请编号> --file-code <文件编号> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --file-code <文件编号>  指定要审核的文件编号 (必填)" << std::endl;
    std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout
        << "  dv audit export A17735869339174558 --file-code F17735869339170001 --action approve"
        << std::endl;
    std::cout
        << "  dv audit export A17735869339174558 --file-code F17735869339170001 --action reject"
        << std::endl;
  } else {
    PrintHelp();
  }
}

}  // namespace audit_commands
