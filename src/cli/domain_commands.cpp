#include "domain_commands.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#include "auth_commands.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace domain_commands {

namespace {
std::string PayerFromPayType(int pay_type) {
  if (pay_type == 1) {
    return "创建者";
  }
  if (pay_type == 2) {
    return "使用者";
  }
  return "";
}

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

std::string DomainStatusFromBackend(int status) {
  if (status == 1) {
    return "运行中";
  }
  if (status == 0) {
    return "已关闭";
  }
  return "未知";
}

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

bool HasMeaningfulText(const std::string& value) {
  return !value.empty() && !export_audit_utils::IsNullLiteral(value);
}

std::string ChooseCreator(const std::string& auth_user_id, const std::string& fallback) {
  return HasMeaningfulText(auth_user_id) ? auth_user_id : fallback;
}

void NormalizeVisibleUsers(std::vector<VisibleUser>* visible_users, const std::string& domain_code) {
  if (!visible_users) {
    return;
  }
  for (auto& visible_user : *visible_users) {
    visible_user.domain_code = domain_code;
  }
}

std::string ResolveDisplayName(Database& db, const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return "-";
  }
  std::string display_name = db.ResolveUserDisplayName(auth_user_id);
  return display_name.empty() ? auth_user_id : display_name;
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
    const DomainInstance* local_instance, const api_client::Client::InstanceListItem& remote_instance,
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
  if (HasMeaningfulText(local_instance.domain_code) && local_instance.domain_code != detail.domain_code) {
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
    error = "未找到用户: " + input +
            "；若传入的是 auth_user_id，请先确保本地已缓存其 auth_user_name";
    return false;
  }

  visible_user.auth_user_id = search_result.info.auth_user_id;
  return true;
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

bool EnsureDomainWritable(const Domain& detail, const std::string& action_text) {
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
    rows.push_back({item.apply_code,
                    DisplayApplicant(db, item.auth_user_id),
                    item.file_name.empty() ? "-" : item.file_name,
                    output::FormatFileSize(item.file_size),
                    ApplyStatusFromBackend(item.is_approved),
                    item.apply_time.empty() ? "-" : item.apply_time,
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

    rows.push_back({audit.apply_code,
                    DisplayAuditApplicant(db, audit),
                    app_name,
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
      rows.push_back({audit.apply_code,
                      applicant,
                      DisplayAuditFileName(item),
                      output::FormatFileSize(item.file_size),
                      export_audit_utils::NormalizeFileStatus(item.status),
                      apply_time,
                      instance_name});
    }
  }
  return rows;
}
}  // namespace

int Execute(const std::string& action, const CommandOptions& options) {
  if (action.empty()) {
    PrintHelp();
    return 0;
  }

  if (options.help) {
    PrintActionHelp(action);
    return 0;
  }

  // Domain operations require login
  if (!auth_commands::IsLoggedIn()) {
    output::PrintError("请先登录。使用 'dv auth login' 登录。");
    return 3;
  }

  if (action == "create") {
    return Create(options);
  } else if (action == "list") {
    return List(options);
  } else if (action == "show") {
    return Show(options);
  } else if (action == "update") {
    return Update(options);
  } else if (action == "close") {
    return Close(options);
  } else if (action == "add-user") {
    return AddUser(options);
  } else if (action == "remove-user") {
    return RemoveUser(options);
  } else if (action == "encrypt") {
    return Encrypt(options);
  } else {
    output::PrintError("未知操作: " + action);
    PrintHelp();
    return 2;
  }
}

int Create(const CommandOptions& options) {
  std::string name = options.GetOption("n", options.GetOption("name"));
  std::string payer = options.GetOption("payer");
  std::string desc = options.GetOption("desc", options.GetOption("description", ""));
  std::string users = options.GetOption("users", "");

  if (name.empty()) {
    output::PrintError("请提供安全域名称 (-n 或 --name)");
    return 2;
  }
  if (payer.empty()) {
    output::PrintError("请提供费用承担方 (--payer): 创建者 或 使用者");
    return 2;
  }
  if (payer != "创建者" && payer != "使用者") {
    output::PrintError("费用承担方必须是“创建者”或“使用者” (--payer)");
    return 2;
  }

  std::string validation_error;
  if (!utils::ValidateDomainName(name, &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }
  if (!utils::ValidateMaxUtf8Length(desc, 500, "安全域描述不能超过500个字符",
                                    &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }

  std::string current_user = auth_commands::GetCurrentUser();

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  if (db.DomainNameExists(name)) {
    output::PrintError("该名称已被使用，请尝试其他名称");
    return 6;
  }

  // Generate key pair using encrypt_utils
  auto key_pair = encrypt_utils::GenerateKeyPair();
  if (key_pair.public_key.empty() || key_pair.private_key.empty()) {
    output::PrintError("生成密钥对失败");
    return 1;
  }
  std::string pub_key = key_pair.public_key;
  std::string private_key = key_pair.private_key;

  std::string created_at = utils::GetCurrentTimestamp();

  // Create domain
  Domain domain;
  domain.name = name;
  domain.creator = current_user;
  domain.status = "运行中";
  domain.payer = payer;
  domain.description = desc;
  domain.public_key = pub_key;
  domain.created_at = created_at;
  domain.updated_at = created_at;

  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法创建安全域");
    return 1;
  }

  std::string token;
  auto current_user_info = db.GetUserByAuthUserId(current_user);
  if (current_user_info) {
    token = current_user_info->token;
  }
  if (token.empty()) {
    output::PrintError("未获取到token，无法调用 /api/domain/create");
    return 1;
  }

  std::string encrypted_private_key;
  std::string openbao_error;
  if (!api.OpenBaoEncryptText(token, private_key, encrypted_private_key, openbao_error)) {
    output::PrintError("使用 OpenBao 加密安全域私钥失败: " + openbao_error);
    return 1;
  }
  domain.private_key = encrypted_private_key;

  // Parse visible users and enrich via local /api/user/searchUserByName
  if (!users.empty()) {
    auto user_list = utils::Split(users, ',');
    for (const auto& u : user_list) {
      VisibleUser vu;
      std::string resolve_error;
      if (!ResolveVisibleUserInput(db, api, token, u, vu, resolve_error)) {
        output::PrintError(resolve_error);
        return 1;
      }
      domain.visible_users.push_back(vu);
    }
  }

  auto create_result = api.CreateDomain(domain, domain.visible_users, token, encrypted_private_key);
  if (!create_result.ok) {
    if (PrintAccountArrearsBlock(create_result.backend_result)) {
      return 1;
    }
    std::string err = create_result.error.empty() ? "" : (": " + create_result.error);
    output::PrintError("调用后端接口失败: 创建安全域" + err);
    return 1;
  }
  if (create_result.domain_code.empty()) {
    output::PrintError("后端未返回domainCode，无法写入本地安全域");
    return 1;
  }
  domain.domain_code = create_result.domain_code;
  for (auto& vu : domain.visible_users) {
    vu.domain_code = domain.domain_code;
  }

  if (!db.AddDomain(domain)) {
    output::PrintError("创建安全域失败");
    return 1;
  }

  // Print success message
  std::cout << std::endl;
  output::PrintSuccess("安全域创建成功！");

  std::string display_domain_code = domain.domain_code.empty() ? pub_key : domain.domain_code;

  std::vector<std::pair<std::string, std::string>> items = {
      {"安全域编号", display_domain_code},
      {"名称", name},
      {"公钥", pub_key},
      {"创建者", ResolveDisplayName(db, current_user)},
      {"状态", "运行中"},
      {"费用承担方", utils::PayerToDisplay(payer)},
      {"创建时间", created_at},
      {"描述", desc.empty() ? "-" : desc}};

  if (!domain.visible_users.empty()) {
    std::string user_str;
    for (size_t i = 0; i < domain.visible_users.size(); ++i) {
      if (i > 0) {
        user_str += ", ";
      }
      user_str += ResolveDisplayName(db, domain.visible_users[i].auth_user_id);
    }
    items.push_back({"可见用户", user_str});
  }

  output::PrintDetailBox("安全域详情", items);

  return 0;
}

int List(const CommandOptions& options) {
  std::string status_filter = options.GetOption("status", "");
  std::string format = options.format;

  // Convert status filter
  if (status_filter == "running") {
    status_filter = "运行中";
  } else if (status_filter == "closed") {
    status_filter = "已关闭";
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();

  // Pull remote domain list. Existing local domains are matched by domain_code
  // and only fields returned by /api/domain/list are refreshed here.
  auto& api = api_client::Client::Instance();
  bool has_remote_accessible_set = false;
  std::set<std::string> remote_accessible_domain_codes;
  if (api.Enabled()) {
    std::string token;
    auto user_info = db.GetUserByAuthUserId(current_user);
    if (user_info) {
      token = user_info->token;
    }
    if (!token.empty()) {
      bool all_remote_list_calls_ok = true;
      bool has_any_remote_list = false;
      std::set<std::string> synced_domain_codes;
      for (int creator_type : {1, 2}) {
        auto list_result = api.ListDomains(token, 1, -1, creator_type);
        if (!list_result.ok) {
          all_remote_list_calls_ok = false;
          continue;
        }
        has_any_remote_list = true;
        if (list_result.domains.empty()) {
          continue;
        }
        for (const auto& remote : list_result.domains) {
          if (remote.domain_code.empty() || remote.domain_public_key.empty()) {
            continue;
          }
          remote_accessible_domain_codes.insert(remote.domain_code);
          if (!synced_domain_codes.insert(remote.domain_code).second) {
            continue;
          }

          Domain domain;
          if (!remote.domain_code.empty()) {
            auto existing_detail = db.GetDomain(remote.domain_code);
            if (existing_detail) {
              domain = *existing_detail;
            }
          }

          if (domain.domain_code.empty()) {
            domain.domain_code = remote.domain_code;
          }
          if (!remote.domain_name.empty()) {
            domain.name = remote.domain_name;
          }
          if (!remote.domain_public_key.empty()) {
            domain.public_key = remote.domain_public_key;
          }
          domain.status = DomainStatusFromBackend(remote.domain_status);
          if (domain.created_at.empty()) {
            domain.created_at = utils::GetCurrentTimestamp();
          }
          domain.updated_at = utils::GetCurrentTimestamp();
          if (creator_type == 1 && domain.creator.empty()) {
            domain.creator = current_user;
          }
          if (creator_type == 2) {
            EnsureSyntheticVisibleUser(&domain, current_user);
          }
          db.UpsertDomainCache(domain);
        }
      }
      has_remote_accessible_set = has_any_remote_list && all_remote_list_calls_ok;
    }
  }

  auto domains = db.GetDomains();

  // Filter domains based on user access
  std::vector<Domain> filtered_domains;
  for (const auto& domain : domains) {
    // Apply status filter
    if (!status_filter.empty() && domain.status != status_filter) {
      continue;
    }

    // Check access:
    // 1) If remote /api/domain/list was called successfully in this run, trust
    // that
    //    returned pubkey set (creatorType=1/2) as the authoritative visible
    //    set.
    // 2) Fallback to local creator/visible_user check when remote set is
    // unavailable.
    bool can_access = false;
    if (has_remote_accessible_set) {
      can_access = remote_accessible_domain_codes.find(domain.domain_code) !=
                   remote_accessible_domain_codes.end();
    } else {
      if (domain.creator == current_user) {
        can_access = true;
      } else {
        for (const auto& vu : domain.visible_users) {
          if (vu.auth_user_id == current_user) {
            can_access = true;
            break;
          }
        }
      }
    }

    if (can_access || current_user.empty()) {
      filtered_domains.push_back(domain);
    }
  }

  std::cout << std::endl;
  std::cout << "安全域列表 (共 " << filtered_domains.size() << " 个)" << std::endl;

  if (filtered_domains.empty()) {
    output::PrintInfo("暂无安全域数据。");
    return 0;
  }

  TablePrinter table;
  table.SetHeaders({"#", "安全域编号", "名称", "公钥", "状态", "创建时间"});

  int index = 1;
  for (const auto& domain : filtered_domains) {
    std::string status = domain.status.empty() ? "未知" : domain.status;
    table.AddRow({std::to_string(index++), domain.domain_code, domain.name, domain.public_key,
                  status, domain.created_at});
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
  std::string current_user = auth_commands::GetCurrentUser();

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  std::string token;

  // Probe backend /api/domain/detail and backfill local cache with complete
  // metadata when available.
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto user_info = db.GetUserByAuthUserId(current_user);
    if (user_info) {
      token = user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (!token.empty() && !domain_code.empty()) {
      auto detail_result = api.DetailDomainInfo(token, domain_code);
      if (detail_result.ok) {
        MergeDomainDetailFromBackend(detail.get(), detail_result, current_user);
        db.UpsertDomainCache(*detail);
      } else if (detail_result.result_code == 403) {
        output::PrintError(detail_result.result_desc.empty() ? "无权限查看该安全域"
                                                             : detail_result.result_desc);
        return 1;
      }
    }
  }

  bool is_creator = (detail->creator == current_user);
  if (!is_creator) {
    section = "info";
  }

  bool needs_instance_sync =
      is_creator &&
      (section == "all" || section == "instances" || section == "whitelist" ||
       section == "exports");
  if (needs_instance_sync && api.Enabled() && !token.empty() && !detail->domain_code.empty()) {
    auto instance_list_result = api.ListDomainInstances(token, detail->domain_code, 1, -1);
    if (instance_list_result.ok) {
      MergeDomainInstancesFromBackend(db, detail.get(), instance_list_result.instances);
    } else {
      std::string warning = "调用 /api/instance/list 失败，使用本地实例缓存";
      if (!instance_list_result.error.empty()) {
        warning += ": " + instance_list_result.error;
      }
      output::PrintWarning(warning);
    }
  }

  std::map<std::string, std::string> instance_names;
  for (const auto& instance : detail->instances) {
    instance_names[instance.instance_code] = instance.name.empty() ? "-" : instance.name;
  }

  std::vector<DomainWhitelistRow> whitelist_rows;
  std::vector<DomainExportRow> export_rows;
  bool show_whitelist_section = is_creator && (section == "all" || section == "whitelist");
  bool show_export_section = is_creator && (section == "all" || section == "exports");
  if (show_whitelist_section || show_export_section) {
    bool whitelist_loaded_from_backend = false;
    bool exports_loaded_from_backend = false;
    if (api.Enabled() && !token.empty() && !detail->domain_code.empty()) {
      if (show_whitelist_section) {
        auto whitelist_result = api.ListInstanceApplies(token, 1, detail->domain_code, 1, -1);
        if (whitelist_result.ok) {
          whitelist_rows = BuildWhitelistRowsFromBackend(db, whitelist_result.items);
          whitelist_loaded_from_backend = true;
        }
      }

      if (show_export_section) {
        auto export_result = api.ListInstanceApplies(token, 2, detail->domain_code, 1, -1);
        if (export_result.ok) {
          export_rows = BuildExportRowsFromBackend(db, export_result.items);
          exports_loaded_from_backend = true;
        }
      }
    }

    if (show_whitelist_section && !whitelist_loaded_from_backend) {
      whitelist_rows = BuildWhitelistRowsFromLocal(db, *detail, instance_names);
    }
    if (show_export_section && !exports_loaded_from_backend) {
      export_rows = BuildExportRowsFromLocal(db, *detail, instance_names);
    }
  }

  std::cout << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
  std::cout << "                        安全域详情" << std::endl;
  std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;

  // Basic info section
  if (section == "all" || section == "info") {
    output::PrintSectionHeader("基本信息");

    std::string display_domain_code =
        detail->domain_code.empty() ? detail->public_key : detail->domain_code;

    std::vector<std::pair<std::string, std::string>> items = {
        {"安全域编号", display_domain_code},
        {"名称", detail->name},
        {"公钥", detail->public_key},
        {"创建者", ResolveDisplayName(db, detail->creator)},
        {"状态", detail->status},
        {"费用承担方", utils::PayerToDisplay(detail->payer)},
        {"创建时间", detail->created_at},
        {"描述", detail->description.empty() ? "-" : detail->description}};
    output::PrintDetailBox("基本信息", items);
  }

  // Visible users section (creator only)
  if (section == "all" || section == "users") {
    output::PrintSectionHeader("可见用户列表");
    std::cout << "(共 " << detail->visible_users.size() << " 人)" << std::endl;

    if (detail->visible_users.empty()) {
      output::PrintInfo("暂无可见用户。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "认证用户名"});
      int idx = 1;
      for (const auto& user : detail->visible_users) {
        table.AddRow({std::to_string(idx++), ResolveDisplayName(db, user.auth_user_id)});
      }
      table.Print();
    }
  }

  // Instances section (creator only)
  if (section == "all" || section == "instances") {
    auto instances = detail->instances;

    output::PrintSectionHeader("安全域实例列表");
    std::cout << "(共 " << instances.size() << " 个)" << std::endl;

    if (instances.empty()) {
      output::PrintInfo("暂无安全域实例。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "实例编号", "实例名称", "状态", "创建时间"});
      int idx = 1;
      for (const auto& inst : instances) {
        table.AddRow(
            {std::to_string(idx++), inst.instance_code, inst.name, inst.status, inst.created_at});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "whitelist") {
    output::PrintSectionHeader("应用白名单列表");
    std::cout << "(共 " << whitelist_rows.size() << " 个)" << std::endl;

    if (whitelist_rows.empty()) {
      output::PrintInfo("暂无应用白名单。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "应用名称", "状态", "申请时间", "安全域实例名称"});
      for (size_t i = 0; i < whitelist_rows.size(); ++i) {
        const auto& row = whitelist_rows[i];
        table.AddRow({std::to_string(i + 1), row.apply_code, row.applicant, row.app_name,
                      row.status, row.apply_time, row.instance_name});
      }
      table.Print();
    }
  }

  if (section == "all" || section == "exports") {
    output::PrintSectionHeader("文件导出列表");
    std::cout << "(共 " << export_rows.size() << " 个)" << std::endl;

    if (export_rows.empty()) {
      output::PrintInfo("暂无文件导出申请。");
    } else {
      TablePrinter table;
      table.SetHeaders({"#", "申请编号", "申请方", "文件名称", "文件大小", "状态", "申请时间",
                        "安全域实例名称"});
      for (size_t i = 0; i < export_rows.size(); ++i) {
        const auto& row = export_rows[i];
        table.AddRow({std::to_string(i + 1), row.apply_code, row.applicant, row.file_name,
                      row.file_size, row.status, row.apply_time, row.instance_name});
      }
      table.Print();
    }
  }

  return 0;
}

int Update(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string desc = options.GetOption("desc", options.GetOption("description", ""));
  std::string trimmed_desc = utils::Trim(desc);

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }
  if (trimmed_desc.empty()) {
    output::PrintError("安全域描述不能为空");
    return 2;
  }

  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(desc, 500, "安全域描述不能超过500个字符",
                                    &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  if (detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能更新安全域描述");
    return 4;
  }
  if (!EnsureDomainWritable(*detail, "更新安全域描述")) {
    return 7;
  }

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string update_error;
    std::string token;
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/domain/update/remarks");
      return 1;
    }
    if (domain_code.empty()) {
      output::PrintError("domainCode为空，无法调用 /api/domain/update/remarks");
      return 1;
    }
    if (!api.UpdateDomainRemarks(token, domain_code, desc, &backend_result, &update_error)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      if (!backend_result.result_desc.empty()) {
        output::PrintError(backend_result.result_desc);
      } else if (!update_error.empty()) {
        output::PrintError(update_error);
      } else {
        output::PrintError("调用后端接口失败: 更新安全域描述");
      }
      return 1;
    }
  }

  if (!db.UpdateDomainStatusAndDescription(detail->domain_code, detail->status, desc)) {
    output::PrintError("更新安全域描述失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域描述更新成功");
  std::cout << "安全域: " << detail->name << std::endl;
  std::cout << "描述: " << desc << std::endl;

  return 0;
}

int Close(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  bool force = options.force;

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  // Check permission
  std::string current_user = auth_commands::GetCurrentUser();
  if (detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能关闭安全域");
    return 4;
  }

  if (detail->status == "已关闭") {
    output::PrintInfo("安全域 \"" + detail->name + "\" 已经是关闭状态。");
    return 0;
  }

  // Confirm
  if (!force) {
    std::cout << std::endl;
    if (!output::Confirm("确认关闭安全域 \"" + detail->name + "\"？", false)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  // Direct API call to /api/domain/disable
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string token;
    auto user_info = db.GetUserByAuthUserId(current_user);
    if (user_info) {
      token = user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/domain/disable");
      return 1;
    }
    if (domain_code.empty()) {
      output::PrintError("domainCode为空，无法调用 /api/domain/disable");
      return 1;
    }
    if (!api.DisableDomain(token, domain_code, &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 关闭安全域");
      return 1;
    }
  }

  // Update domain status
  if (!db.UpdateDomainStatus(detail->domain_code, "已关闭")) {
    output::PrintError("关闭安全域失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域 \"" + detail->name + "\" 已关闭。");

  return 0;
}

int AddUser(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string user = options.GetOption("u", options.GetOption("user"));

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }
  if (user.empty()) {
    output::PrintError("请提供要添加的用户账号 (-u 或 --user)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  // Check permission
  std::string current_user = auth_commands::GetCurrentUser();
  if (detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能添加可见用户");
    return 4;
  }
  if (!EnsureDomainWritable(*detail, "添加可见用户")) {
    return 7;
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
  }

  // Resolve user input to auth_user_id.
  VisibleUser new_user;
  new_user.domain_code = detail->domain_code;
  std::string resolve_error;
  if (!ResolveVisibleUserInput(db, api, token, user, new_user, resolve_error)) {
    output::PrintError(resolve_error);
    return 1;
  }

  if (HasVisibleUserAuthUserId(detail->visible_users, new_user.auth_user_id)) {
    output::PrintError("用户 \"" + ResolveDisplayName(db, new_user.auth_user_id) +
                       "\" 已在可见用户列表中");
    return 6;
  }

  detail->visible_users.push_back(new_user);

  // Direct API call to /api/domain/update with full visible users
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string update_error;
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/domain/update");
      return 1;
    }
    if (domain_code.empty()) {
      output::PrintError("domainCode为空，无法调用 /api/domain/update");
      return 1;
    }
    if (!api.UpdateDomainVisibleUsers(token, domain_code, detail->visible_users, &backend_result,
                                      &update_error)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      if (!update_error.empty()) {
        output::PrintError(update_error);
      } else {
        output::PrintError("调用后端接口失败: 添加可见用户");
      }
      return 1;
    }
  }

  if (!db.UpdateDomain(detail->domain_code, *detail)) {
    output::PrintError("添加用户失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("已将用户 \"" + ResolveDisplayName(db, new_user.auth_user_id) +
                       "\" 添加到安全域 \"" + detail->name + "\" 的可见用户列表。");

  std::cout << std::endl << "当前可见用户: ";
  for (size_t i = 0; i < detail->visible_users.size(); ++i) {
    if (i > 0) {
      std::cout << ", ";
    }
    std::cout << ResolveDisplayName(db, detail->visible_users[i].auth_user_id);
  }
  std::cout << std::endl;

  return 0;
}

int RemoveUser(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string user = options.GetOption("u", options.GetOption("user"));

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }
  if (user.empty()) {
    output::PrintError("请提供要移除的用户账号 (-u 或 --user)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  // Check permission
  std::string current_user = auth_commands::GetCurrentUser();
  if (detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能移除可见用户");
    return 4;
  }
  if (!EnsureDomainWritable(*detail, "移除可见用户")) {
    return 7;
  }

  std::string remove_auth_user_id;
  for (const auto& visible_user : detail->visible_users) {
    if (visible_user.auth_user_id == user) {
      remove_auth_user_id = visible_user.auth_user_id;
      break;
    }
  }

  if (remove_auth_user_id.empty()) {
    std::set<std::string> matched_auth_user_ids;
    for (const auto& local_user : db.FindUsersByName(user)) {
      if (!local_user.auth_user_id.empty() &&
          HasVisibleUserAuthUserId(detail->visible_users, local_user.auth_user_id)) {
        matched_auth_user_ids.insert(local_user.auth_user_id);
      }
    }

    if (matched_auth_user_ids.size() == 1) {
      remove_auth_user_id = *matched_auth_user_ids.begin();
    } else if (matched_auth_user_ids.size() > 1) {
      output::PrintError("存在多个同名可见用户，请改用 auth_user_id 删除");
      return 7;
    }
  }

  if (remove_auth_user_id.empty()) {
    output::PrintError("用户 \"" + user + "\" 不在可见用户列表中");
    return 5;
  }

  detail->visible_users.erase(
      std::remove_if(detail->visible_users.begin(), detail->visible_users.end(),
                     [&remove_auth_user_id](const VisibleUser& visible_user) {
                       return visible_user.auth_user_id == remove_auth_user_id;
                     }),
      detail->visible_users.end());

  // Direct API call to /api/domain/update with full visible users
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string update_error;
    std::string token;
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/domain/update");
      return 1;
    }
    if (domain_code.empty()) {
      output::PrintError("domainCode为空，无法调用 /api/domain/update");
      return 1;
    }
    if (!api.UpdateDomainVisibleUsers(token, domain_code, detail->visible_users, &backend_result,
                                      &update_error)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      if (!update_error.empty()) {
        output::PrintError(update_error);
      } else {
        output::PrintError("调用后端接口失败: 移除可见用户");
      }
      return 1;
    }
  }

  if (!db.UpdateDomain(detail->domain_code, *detail)) {
    output::PrintError("移除用户失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("已将用户 \"" + ResolveDisplayName(db, remove_auth_user_id) +
                       "\" 从安全域 \"" + detail->name + "\" 的可见用户列表中移除。");

  std::cout << std::endl << "当前可见用户: ";
  if (detail->visible_users.empty()) {
    std::cout << "(无)";
  } else {
    for (size_t i = 0; i < detail->visible_users.size(); ++i) {
      if (i > 0) {
        std::cout << ", ";
      }
      std::cout << ResolveDisplayName(db, detail->visible_users[i].auth_user_id);
    }
  }
  std::cout << std::endl;

  return 0;
}

int Encrypt(const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string file_path = options.GetOption("f", options.GetOption("file"));
  std::string output_path = options.GetOption("o", options.GetOption("output", ""));

  if (identifier.empty()) {
    output::PrintError("请提供目标安全域名称、安全域编号或公钥");
    return 2;
  }
  if (file_path.empty()) {
    output::PrintError("请提供要加密的文件路径 (-f 或 --file)");
    return 2;
  }

  if (!utils::FileExists(file_path)) {
    output::PrintError("文件不存在: " + file_path);
    return 9;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  if (detail->status == "已关闭") {
    output::PrintError("安全域 \"" + detail->name + "\" 已关闭，处于只读状态，无法加密文件至安全域");
    return 7;
  }
  if (detail->status != "运行中") {
    output::PrintError("安全域 \"" + detail->name + "\" 不在运行状态，无法加密文件");
    return 7;
  }

  // Generate unique output path
  if (output_path.empty()) {
    output_path = encrypt_utils::GenerateSealedPath(file_path, "");
  } else {
    output_path = encrypt_utils::EnsureUniquePath(output_path);
  }

  // Perform real encryption using encrypt_utils
  std::cout << std::endl;
  std::cout << "正在加密文件..." << std::endl;

  uintmax_t input_bytes = SafeFileSize(file_path);
  std::atomic<bool> encrypt_done(false);
  std::atomic<int> encrypt_result(1);

  std::thread worker([&encrypt_done, &encrypt_result, &file_path, &detail, output_path]() {
    encrypt_result.store(encrypt_utils::EncryptFile(file_path, output_path, detail->public_key));
    encrypt_done.store(true);
  });

  int last_percent = 0;
  while (!encrypt_done.load()) {
    uintmax_t output_bytes = SafeFileSize(output_path);
    if (output_bytes > 0 || input_bytes == 0) {
      int percent = CalculateEncryptPercent(output_bytes, input_bytes);
      if (percent != last_percent) {
        PrintEncryptProgressLine(percent);
        last_percent = percent;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  worker.join();
  int result = encrypt_result.load();

  if (result != 0) {
    std::cout << std::endl;
    output::PrintError("文件加密失败，错误码: " + std::to_string(result));
    return 1;
  }

  PrintEncryptProgressLine(100);
  std::cout << std::endl;
  std::cout << std::endl;

  output::PrintSuccess("加密成功！");
  std::cout << "原文件: " << file_path << std::endl;
  std::cout << "加密文件: " << output_path << std::endl;
  std::cout << "目标安全域: " << detail->name << std::endl;

  return 0;
}

void PrintHelp() {
  std::cout << "安全域管理命令 (dv domain)" << std::endl;
  std::cout << std::endl;
  std::cout << "操作:" << std::endl;
  std::cout << "  create      创建安全域" << std::endl;
  std::cout << "  list        查看安全域列表" << std::endl;
  std::cout << "  show        查看安全域详情" << std::endl;
  std::cout << "  update      更新安全域描述" << std::endl;
  std::cout << "  close       关闭安全域" << std::endl;
  std::cout << "  add-user    添加可见用户" << std::endl;
  std::cout << "  remove-user 移除可见用户" << std::endl;
  std::cout << "  encrypt     加密文件至安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "create 选项:" << std::endl;
  std::cout << "  -n, --name <名称>    安全域名称 (2~32字符，仅支持中文、英文、数字、_、-，必填)"
            << std::endl;
  std::cout << "  --payer <承担方>     费用承担方: 创建者/使用者 (必填)" << std::endl;
  std::cout << "  --desc <描述>        安全域描述 (可选，最多500字符)" << std::endl;
  std::cout << "  --users <用户列表>   可见用户，逗号分隔" << std::endl;
  std::cout << std::endl;
  std::cout << "list 选项:" << std::endl;
  std::cout << "  --status <状态>  按状态筛选: running/closed" << std::endl;
  std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
  std::cout << std::endl;
  std::cout << "show 选项:" << std::endl;
  std::cout << "  --section <部分>  显示部分: info/users/instances/whitelist/exports/all"
            << std::endl;
  std::cout << std::endl;
  std::cout << "update 选项:" << std::endl;
  std::cout << "  --desc <描述>        安全域描述 (必填，最多500字符)" << std::endl;
  std::cout << "  --description <描述> --desc 的别名" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain create -n \"研发数据域\" --payer 创建者 --desc "
               "\"研发敏感数据\""
            << std::endl;
  std::cout << "  dv domain list" << std::endl;
  std::cout << "  dv domain show \"研发数据域\"" << std::endl;
  std::cout << "  dv domain update \"研发数据域\" --desc \"新的描述\"" << std::endl;
  std::cout << "  dv domain add-user \"研发数据域\" -u user1" << std::endl;
  std::cout << "  dv domain encrypt \"研发数据域\" -f /path/to/file.docx" << std::endl;
}

void PrintActionHelp(const std::string& action) {
  if (action == "create") {
    std::cout << "创建安全域 (dv domain create)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain create [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  -n, --name <名称>    安全域名称 (2~32字符，仅支持中文、英文、数字、_、-，必填)"
              << std::endl;
    std::cout << "  --payer <承担方>     费用承担方: 创建者/使用者 (必填)" << std::endl;
    std::cout << "  --desc <描述>        安全域描述 (可选，最多500字符)" << std::endl;
    std::cout << "  --users <用户列表>   可见用户，逗号分隔" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain create -n \"研发数据域\" --payer 创建者" << std::endl;
    std::cout << "  dv domain create -n \"财务数据域\" --payer 使用者 --desc "
                 "\"财务敏感数据\" --users alice,bob"
              << std::endl;
  } else if (action == "list") {
    std::cout << "查看安全域列表 (dv domain list)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain list [选项]" << std::endl;
    std::cout << "说明: 展示我创建的安全域，以及他人创建但共享给我的安全域" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --status <状态>  按状态筛选: running/closed" << std::endl;
    std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain list" << std::endl;
    std::cout << "  dv domain list --status running" << std::endl;
    std::cout << "  dv domain list --format json" << std::endl;
  } else if (action == "show") {
    std::cout << "查看安全域详情 (dv domain show)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain show <安全域名称|安全域编号|公钥> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --section <部分>  显示部分: "
                 "info/users/instances/whitelist/exports/all (默认: all)"
              << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain show \"研发数据域\"" << std::endl;
    std::cout << "  dv domain show \"研发数据域\" --section users" << std::endl;
  } else if (action == "update") {
    std::cout << "更新安全域描述 (dv domain update)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain update <安全域名称|安全域编号|公钥> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --desc <描述>         安全域描述 (必填，最多500字符)" << std::endl;
    std::cout << "  --description <描述>  --desc 的别名" << std::endl;
    std::cout << std::endl;
    std::cout << "注意: 仅安全域创建者可更新描述，且描述不能为空或纯空白。" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain update \"研发数据域\" --desc \"更新后的描述\"" << std::endl;
    std::cout << "  dv domain update D17736000000000001 --description \"新的描述\"" << std::endl;
  } else if (action == "close") {
    std::cout << "关闭安全域 (dv domain close)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain close <安全域名称|安全域编号|公钥> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  --force  跳过确认提示" << std::endl;
    std::cout << std::endl;
    std::cout << "注意: 关闭安全域后，所有相关实例将被停止，加密文件将无法访问。" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain close \"研发数据域\"" << std::endl;
    std::cout << "  dv domain close \"研发数据域\" --force" << std::endl;
  } else if (action == "add-user") {
    std::cout << "添加可见用户 (dv domain add-user)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain add-user <安全域名称|安全域编号|公钥> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  -u, --user <用户账号>  要添加的用户账号 (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain add-user \"研发数据域\" -u alice" << std::endl;
  } else if (action == "remove-user") {
    std::cout << "移除可见用户 (dv domain remove-user)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain remove-user <安全域名称|安全域编号|公钥> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  -u, --user <用户账号>  要移除的用户账号 (必填)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain remove-user \"研发数据域\" -u alice" << std::endl;
  } else if (action == "encrypt") {
    std::cout << "加密文件至安全域 (dv domain encrypt)" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv domain encrypt <安全域名称|安全域编号|公钥> [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "选项:" << std::endl;
    std::cout << "  -f, --file <文件路径>    要加密的文件路径 (必填)" << std::endl;
    std::cout << "  -o, --output <输出路径>  加密后文件的输出路径 (默认: "
                 "原文件名.sealed)"
              << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain encrypt \"研发数据域\" -f /path/to/file.docx" << std::endl;
    std::cout << "  dv domain encrypt \"研发数据域\" -f data.xlsx -o "
                 "data_encrypted.sealed"
              << std::endl;
  } else {
    PrintHelp();
  }
}

}  // namespace domain_commands
