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
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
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
namespace {

class AddWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "add-whitelist"; }
  const char* Summary() const override { return "添加应用白名单"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AddWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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

void AddWhitelistCommand::PrintHelp() const {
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

}  // namespace

std::unique_ptr<cli_support::Command> MakeAddWhitelistCommand() {
  return std::make_unique<AddWhitelistCommand>();
}

int AddWhitelist(const CommandOptions& options) {
  return AddWhitelistCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
