#include "cli/commands/domain/common.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::ChooseCreator;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::PayerFromPayType;

namespace domain_commands {

uintmax_t SafeFileSize(const std::string& path) {
  std::error_code ec;
  auto size = std::filesystem::file_size(path, ec);
  if (ec) {
    return 0;
  }
  return size;
}

void PrintEncryptProgressLine(int percent) {
  const int Width = 40;
  int clamped = std::max(0, std::min(100, percent));
  int filled = (clamped * Width) / 100;
  std::string bar(static_cast<size_t>(filled), '#');
  bar += std::string(static_cast<size_t>(Width - filled), ' ');
  std::cout << "\r" << bar << " " << clamped << "%" << std::flush;
}

int CalculateEncryptPercent(uintmax_t output_bytes, uintmax_t input_bytes) {
  double denominator = std::max<uintmax_t>(1, input_bytes);
  double ratio = static_cast<double>(output_bytes) / static_cast<double>(denominator);
  int percent = static_cast<int>(std::max(1.0, ratio * 100.0));
  return std::max(1, std::min(99, percent));
}

void NormalizeVisibleUsers(std::vector<VisibleUser>* visible_users,
                           const std::string& domain_code) {
  if (!visible_users) {
    return;
  }
  for (auto& visible_user : *visible_users) {
    visible_user.domain_code = domain_code;
  }
}

bool HasVisibleUserAuthUserId(const std::vector<VisibleUser>& visible_users,
                              const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return false;
  }
  for (const auto& visible_user : visible_users) {
    if (visible_user.auth_user_id == auth_user_id) {
      return true;
    }
  }
  return false;
}

void EnsureSyntheticVisibleUser(Domain* domain, const std::string& current_user) {
  if (!domain || current_user.empty() ||
      HasVisibleUserAuthUserId(domain->visible_users, current_user)) {
    return;
  }

  VisibleUser visible_user;
  visible_user.domain_code = domain->domain_code;
  visible_user.auth_user_id = current_user;
  domain->visible_users.push_back(visible_user);
}

void MergeDomainDetailFromBackend(Domain* domain,
                                  const api_client::Client::DomainDetailResult& detail_result,
                                  const std::string& current_user) {
  if (!domain) {
    return;
  }

  if (!detail_result.domain_code.empty()) {
    domain->domain_code = detail_result.domain_code;
  }
  if (!detail_result.domain_name.empty()) {
    domain->name = detail_result.domain_name;
  }
  if (!detail_result.domain_public_key.empty()) {
    domain->public_key = detail_result.domain_public_key;
  }
  if (detail_result.domain_status != -1) {
    domain->status = DomainStatusFromBackend(detail_result.domain_status);
  }
  domain->description = detail_result.remarks;
  if (!detail_result.auth_user_id.empty()) {
    domain->creator = detail_result.auth_user_id;
  }
  std::string payer = PayerFromPayType(detail_result.pay_type);
  if (!payer.empty()) {
    domain->payer = payer;
  }
  if (!detail_result.create_time.empty()) {
    domain->created_at = detail_result.create_time;
  }

  domain->visible_users = detail_result.visible_users;
  NormalizeVisibleUsers(&domain->visible_users, domain->domain_code);
  if (!current_user.empty() && domain->creator != current_user) {
    EnsureSyntheticVisibleUser(domain, current_user);
  }
  domain->updated_at = utils::GetCurrentTimestamp();
}

DomainInstance MergeDomainInstanceFromBackend(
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

void PersistMergedDomainInstance(Database& db, const DomainInstance& instance) {
  if (instance.instance_code.empty()) {
    output::PrintWarning("后端实例信息缺少 instanceCode，跳过更新本地实例缓存。");
    return;
  }
  if (instance.domain_code.empty() || instance.status.empty() || instance.name.empty() ||
      instance.creator.empty()) {
    output::PrintWarning("后端实例信息不完整，跳过更新本地实例缓存: " + instance.instance_code);
    return;
  }

  DomainInstance persisted = instance;
  if (!db.SaveDomainInstance(persisted)) {
    output::PrintWarning("更新本地实例缓存失败: " + instance.instance_code);
  }
}

void DeleteStaleLocalDomainInstance(Database& db, const Domain& detail,
                                    const DomainInstance& local_instance) {
  if (local_instance.instance_code.empty()) {
    return;
  }
  if (HasMeaningfulText(local_instance.domain_code) &&
      local_instance.domain_code != detail.domain_code) {
    return;
  }
  if (!db.DeleteInstanceByCode(local_instance.instance_code)) {
    output::PrintWarning("清理本地已删除实例缓存失败: " + local_instance.instance_code);
  }
}

void MergeDomainInstancesFromBackend(
    Database& db, Domain* detail,
    const std::vector<api_client::Client::InstanceListItem>& remote_instances) {
  if (!detail) {
    return;
  }

  std::map<std::string, DomainInstance> local_instances_by_code;
  for (const auto& local_instance : detail->instances) {
    if (!local_instance.instance_code.empty()) {
      local_instances_by_code[local_instance.instance_code] = local_instance;
    }
  }

  std::vector<DomainInstance> merged_instances;
  merged_instances.reserve(std::max(detail->instances.size(), remote_instances.size()));
  std::set<std::string> merged_codes;

  for (const auto& remote_instance : remote_instances) {
    if (!HasMeaningfulText(remote_instance.instance_code)) {
      output::PrintWarning("后端返回存在缺少 instanceCode 的实例记录，已跳过。");
      continue;
    }

    auto insert_result = merged_codes.insert(remote_instance.instance_code);
    if (!insert_result.second) {
      continue;
    }

    auto local_it = local_instances_by_code.find(remote_instance.instance_code);
    DomainInstance merged = MergeDomainInstanceFromBackend(
        local_it == local_instances_by_code.end() ? nullptr : &local_it->second, remote_instance,
        detail->domain_code);
    PersistMergedDomainInstance(db, merged);
    merged_instances.push_back(std::move(merged));
  }

  for (const auto& local_instance : detail->instances) {
    if (local_instance.instance_code.empty() ||
        merged_codes.find(local_instance.instance_code) != merged_codes.end()) {
      continue;
    }
    DeleteStaleLocalDomainInstance(db, *detail, local_instance);
  }

  detail->instances = std::move(merged_instances);
}

bool ResolveVisibleUserInput(Database& db, api_client::Client& api, const std::string& token,
                             const std::string& input, VisibleUser& visible_user,
                             std::string& error) {
  error.clear();
  visible_user = VisibleUser();
  if (input.empty()) {
    error = "用户标识不能为空";
    return false;
  }

  auto local_by_auth_id = db.GetUserByAuthUserId(input);
  if (local_by_auth_id) {
    visible_user.auth_user_id = local_by_auth_id->auth_user_id;
    return true;
  }

  if (!api.Enabled()) {
    error = "本地缺少用户缓存，且后端接口未启用，无法解析用户: " + input;
    return false;
  }
  if (token.empty()) {
    error = "缺少登录token，无法调用 /api/user/searchUserByName";
    return false;
  }

  auto search_result = api.UserSearch(token, input);
  if (!search_result.ok) {
    error = "用户搜索失败: " + search_result.error;
    return false;
  }
  if (!search_result.info.exist || search_result.info.auth_user_id.empty()) {
    error =
        "未找到用户: " + input + "；若传入的是 auth_user_id，请先确保本地已缓存其 auth_user_name";
    return false;
  }

  visible_user.auth_user_id = search_result.info.auth_user_id;
  return true;
}

bool EnsureDomainWritable(const Domain& detail, const std::string& action_text) {
  if (detail.status != "已关闭") {
    return true;
  }
  output::PrintError("安全域 \"" + detail.name + "\" 已关闭，处于只读状态，无法" + action_text);
  return false;
}

std::string ApplyStatusFromBackend(int is_approved) {
  switch (is_approved) {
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

std::string DisplayApplicant(Database& db, const std::string& auth_user_id) {
  return ResolveDisplayName(db, auth_user_id);
}

std::string DisplayAuditApplicant(Database& db, const Audit& audit) {
  return ResolveDisplayName(db, audit.applicant);
}

std::string DisplayAuditFileName(const FileItem& item) {
  if (!item.file_name.empty()) {
    return item.file_name;
  }
  if (!item.file_path.empty()) {
    return utils::GetFileName(item.file_path);
  }
  return "-";
}

std::string ResolveInstanceName(Database& db, const std::map<std::string, std::string>& instances,
                                const std::string& instance_code) {
  auto it = instances.find(instance_code);
  if (it != instances.end() && !it->second.empty()) {
    return it->second;
  }
  auto instance = db.GetDomainInstance(instance_code);
  if (instance && !instance->name.empty()) {
    return instance->name;
  }
  return "-";
}

std::string AggregateGroupedApplyStatus(const std::vector<int>& is_approved_values) {
  bool has_rejected = false;
  bool has_authorized = false;
  for (int is_approved : is_approved_values) {
    std::string status = ApplyStatusFromBackend(is_approved);
    if (status == "待审核") {
      return status;
    }
    if (status == "已拒绝") {
      has_rejected = true;
    } else if (status == "已授权") {
      has_authorized = true;
    } else {
      return "待审核";
    }
  }
  if (has_rejected) {
    return "已拒绝";
  }
  if (has_authorized) {
    return "已授权";
  }
  return "待审核";
}

std::vector<DomainWhitelistRow> BuildWhitelistRowsFromBackend(
    Database& db, const std::vector<api_client::Client::InstanceApplyListItem>& items) {
  struct GroupedWhitelistApply {
    DomainWhitelistRow row;
    std::vector<int> states;
  };

  std::vector<GroupedWhitelistApply> grouped_rows;
  std::map<std::string, size_t> group_index_by_apply_code;
  for (const auto& item : items) {
    if (item.apply_code.empty()) {
      continue;
    }

    auto it = group_index_by_apply_code.find(item.apply_code);
    if (it == group_index_by_apply_code.end()) {
      GroupedWhitelistApply grouped;
      grouped.row.apply_code = item.apply_code;
      grouped.row.applicant = DisplayApplicant(db, item.auth_user_id);
      grouped.row.app_name = item.file_name.empty() ? "-" : item.file_name;
      grouped.row.apply_time = item.apply_time.empty() ? "-" : item.apply_time;
      grouped.row.instance_name = item.instance_name.empty() ? "-" : item.instance_name;
      grouped.states.push_back(item.is_approved);
      group_index_by_apply_code[item.apply_code] = grouped_rows.size();
      grouped_rows.push_back(grouped);
      continue;
    }

    auto& grouped = grouped_rows[it->second];
    grouped.states.push_back(item.is_approved);
    if (grouped.row.applicant == "-" && DisplayApplicant(db, item.auth_user_id) != "-") {
      grouped.row.applicant = DisplayApplicant(db, item.auth_user_id);
    }
    if (grouped.row.app_name == "-" && !item.file_name.empty()) {
      grouped.row.app_name = item.file_name;
    }
    if (grouped.row.apply_time == "-" && !item.apply_time.empty()) {
      grouped.row.apply_time = item.apply_time;
    }
    if (grouped.row.instance_name == "-" && !item.instance_name.empty()) {
      grouped.row.instance_name = item.instance_name;
    }
  }

  std::vector<DomainWhitelistRow> rows;
  rows.reserve(grouped_rows.size());
  for (auto& grouped : grouped_rows) {
    grouped.row.status = AggregateGroupedApplyStatus(grouped.states);
    rows.push_back(grouped.row);
  }
  return rows;
}

std::vector<DomainExportRow> BuildExportRowsFromBackend(
    Database& db, const std::vector<api_client::Client::InstanceApplyListItem>& items) {
  std::vector<DomainExportRow> rows;
  rows.reserve(items.size());
  for (const auto& item : items) {
    if (item.apply_code.empty()) {
      continue;
    }
    rows.push_back(
        {item.apply_code, DisplayApplicant(db, item.auth_user_id),
         item.file_name.empty() ? "-" : item.file_name, output::FormatFileSize(item.file_size),
         ApplyStatusFromBackend(item.is_approved), item.apply_time.empty() ? "-" : item.apply_time,
         item.instance_name.empty() ? "-" : item.instance_name});
  }
  return rows;
}

std::vector<DomainWhitelistRow> BuildWhitelistRowsFromLocal(
    Database& db, const Domain& detail, const std::map<std::string, std::string>& instances) {
  std::vector<DomainWhitelistRow> rows;
  for (const auto& audit : detail.audits) {
    if (audit.apply_type != 1) {
      continue;
    }

    std::string app_name = "-";
    if (!audit.file_items.empty()) {
      app_name = DisplayAuditFileName(audit.file_items.front());
    }

    rows.push_back({audit.apply_code, DisplayAuditApplicant(db, audit), app_name,
                    audit.status.empty() ? "待审核" : audit.status,
                    audit.apply_time.empty() ? "-" : audit.apply_time,
                    ResolveInstanceName(db, instances, audit.instance_code)});
  }
  return rows;
}

std::vector<DomainExportRow> BuildExportRowsFromLocal(
    Database& db, const Domain& detail, const std::map<std::string, std::string>& instances) {
  std::vector<DomainExportRow> rows;
  for (const auto& audit : detail.audits) {
    if (audit.apply_type != 2) {
      continue;
    }

    std::string instance_name = ResolveInstanceName(db, instances, audit.instance_code);
    std::string applicant = DisplayAuditApplicant(db, audit);
    std::string apply_time = audit.apply_time.empty() ? "-" : audit.apply_time;
    if (audit.file_items.empty()) {
      rows.push_back({audit.apply_code, applicant, "-", output::FormatFileSize(0),
                      audit.status.empty() ? "待审核" : audit.status, apply_time, instance_name});
      continue;
    }

    for (const auto& item : audit.file_items) {
      rows.push_back({audit.apply_code, applicant, DisplayAuditFileName(item),
                      output::FormatFileSize(item.file_size),
                      export_audit_utils::NormalizeFileStatus(item.status), apply_time,
                      instance_name});
    }
  }
  return rows;
}

}  // namespace domain_commands
