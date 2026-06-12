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

class RemoveWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "remove-whitelist"; }
  const char* Summary() const override { return "移除应用白名单"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int RemoveWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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

  auto ioctl_result = ctx.trammel.RemoveProcWhitelist(trammel_domain_id, removed_file.file_path,
                                                      removed_file.file_hash);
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

void RemoveWhitelistCommand::PrintHelp() const {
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

}  // namespace

std::unique_ptr<cli_support::Command> MakeRemoveWhitelistCommand() {
  return std::make_unique<RemoveWhitelistCommand>();
}

int RemoveWhitelist(const CommandOptions& options) {
  return RemoveWhitelistCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
