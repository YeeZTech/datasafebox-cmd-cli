#include "services/auto_submit_service.h"

#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <core/byte.h>
#include <crypto/stdeth.h>
#include <toolkit/terminus.h>

#include "crypto/encrypt_utils.h"
#include "kernel/trammel_client.h"
#include "services/audit_file_items.h"
#include "services/backend_labels.h"
#include "services/instance_extra.h"
#include "services/instance_sync.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace services {
namespace {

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

}  // namespace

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
    if (!kernel::GetTrammelClient().AddProcWhitelist(trammel_domain_id, main_item->file_path,
                                                     main_item->file_hash, ioctl_error)) {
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
      if (!kernel::GetTrammelClient().AddFileWhitelist(item.file_path, item.file_hash,
                                                       ioctl_error)) {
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
  domain.status = DomainStatusFromBackend(detail_result.domain_status);
  domain.payer = PayerFromPayType(detail_result.pay_type, "创建者");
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
  if (!kernel::GetTrammelClient().AddProcWhitelist(trammel_domain_id, main_item_mut->file_path,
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
  if (!kernel::GetTrammelClient().AddFileWhitelist(target_item_mut->file_path,
                                                   target_item_mut->file_hash, ioctl_error)) {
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

void AutoSubmitService::SubmitWhitelistAuditsForShow(const DomainInstance& instance,
                                                     const Domain* domain,
                                                     std::vector<Audit>& audits,
                                                     AutoSubmitSummary& summary) {
  AutoSubmitWhitelistAuditsForShow(db_, instance, domain, audits, summary);
}

void AutoSubmitService::SubmitExportAuditsForShow(const Domain* domain, std::vector<Audit>& audits,
                                                  AutoSubmitSummary& summary) {
  AutoSubmitExportAuditsForShow(db_, domain, audits, summary);
}

bool AutoSubmitService::SubmitApplyTarget(const std::string& token, const std::string& current_user,
                                          const ApplyAutoSubmitTarget& target,
                                          AutoSubmitSummary& summary) {
  return AutoSubmitApplyTargetImpl(db_, api_, token, current_user, target, summary);
}

}  // namespace services
