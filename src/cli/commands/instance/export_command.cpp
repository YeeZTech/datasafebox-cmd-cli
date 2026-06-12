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

class ExportFileCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "export"; }
  const char* Summary() const override { return "申请导出文件"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ExportFileCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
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

void ExportFileCommand::PrintHelp() const {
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

}  // namespace

std::unique_ptr<cli_support::Command> MakeExportFileCommand() {
  return std::make_unique<ExportFileCommand>();
}

int ExportFile(const CommandOptions& options) {
  return ExportFileCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
