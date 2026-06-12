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

class CreateCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "create"; }
  const char* Summary() const override { return "创建安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int CreateCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string domain_id = options.GetOption("d", options.GetOption("domain"));
  std::string name = options.GetOption("n", options.GetOption("name"));
  std::string disk = options.GetOption("disk");
  std::string whitelist = options.GetOption("whitelist", "");

  if (domain_id.empty()) {
    output::PrintError("请提供所属安全域 (-d 或 --domain)");
    return 2;
  }
  if (name.empty()) {
    output::PrintError("请提供实例名称 (-n 或 --name)");
    return 2;
  }
  if (disk.empty()) {
    output::PrintError("请提供磁盘分区路径 (--disk)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, domain_id, rc);
  if (!domain) {
    return rc;
  }

  auto domain_detail = db.GetDomain(domain->domain_code);
  if (!domain_detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  if (domain_detail->status != "运行中") {
    output::PrintError("安全域 \"" + domain_detail->name + "\" 不在运行状态，无法创建实例");
    return 7;
  }

  storage::CreateDiskTarget disk_target;
  std::string disk_target_error;
  if (!ctx.disk.ResolveCreateDiskTarget(disk, disk_target, disk_target_error)) {
    output::PrintError("创建安全域实例失败：--disk 必须是未挂载的磁盘分区块设备路径。原因: " +
                       disk_target_error);
    return 2;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  std::string created_at = utils::GetCurrentTimestamp();
  const std::string& volume_id = disk_target.volume_id;
  const long long volume_size_bytes = disk_target.volume_size_bytes;
  bool volume_check_ok = volume_id.empty();
  if (!volume_id.empty() && db.IsVolumeIdUsed(volume_id, &volume_check_ok)) {
    std::string occupied_instance_code = db.GetInstanceCodeByVolumeId(volume_id);
    std::string occupied_disk = db.GetDiskPartitionByVolumeId(volume_id);
    if (occupied_instance_code.empty()) {
      occupied_instance_code = "未知";
    }
    if (occupied_disk.empty()) {
      occupied_disk = disk_target.device_path;
    }
    output::PrintError("设备已被安全域实例 \"" + occupied_instance_code +
                       "\" 占用，无法创建安全域实例。设备UUID: \"" + volume_id +
                       "\"，设备路径: \"" + occupied_disk + "\"");
    return 2;
  }
  if (!volume_check_ok) {
    output::PrintError("无法校验设备是否被占用，请稍后重试。");
    return 1;
  }

  // Create instance detail
  DomainInstance instance;
  instance.domain_code = domain_detail->domain_code;
  instance.status = "待审核";
  instance.name = name;
  instance.creator = current_user;
  instance.disk_partition = disk_target.device_path;
  instance.created_at = created_at;
  instance.volume_id = volume_id;
  instance.volume_size = volume_size_bytes;

  std::vector<api_client::Client::ApplyFile> apply_files;
  std::vector<api_client::Client::ApplyFile> local_acl_files;
  if (!whitelist.empty()) {
    auto whitelist_paths = utils::Split(whitelist, ',');
    if (whitelist_paths.size() != 1) {
      output::PrintError("创建实例时 --whitelist 仅支持单个应用程序路径");
      return 2;
    }

    std::string normalized_path = utils::NormalizePath(whitelist_paths.front());
    api_client::Client::ApplyFile main_acl_file;
    std::string apply_file_error;
    if (!internal::BuildApplyFileFromPath(normalized_path, main_acl_file, apply_file_error)) {
      output::PrintError(apply_file_error);
      return 2;
    }

    auto apply_files_result = internal::BuildWhitelistApplyFiles(normalized_path, main_acl_file);
    if (!apply_files_result.ok) {
      output::PrintError("构建应用白名单申请文件列表失败: " + apply_files_result.error);
      return 1;
    }
    if (!apply_files_result.skipped_virtual_deps.empty()) {
      output::PrintWarning("已跳过无真实路径的动态依赖项: " +
                           utils::Join(apply_files_result.skipped_virtual_deps, ", "));
    }

    apply_files = apply_files_result.files;
    main_acl_file.is_master = 1;
    local_acl_files.push_back(main_acl_file);
  }

  instance.acl = BuildAclJson(local_acl_files);
  UpdateWhitelistFromAcl(instance, local_acl_files);

  std::string token;
  auto current_user_info = db.GetUserByAuthUserId(current_user);
  if (current_user_info) {
    token = current_user_info->token;
  }
  std::string domain_code =
      domain_detail->domain_code.empty() ? domain->domain_code : domain_detail->domain_code;

  // Direct API call to /api/instance/create
  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法创建安全域实例");
    return 1;
  }
  if (token.empty()) {
    output::PrintError("未获取到token，无法调用 /api/instance/create");
    return 1;
  }
  if (domain_code.empty()) {
    output::PrintError("domainCode为空，无法调用 /api/instance/create");
    return 1;
  }

  auto create_result = api.CreateDomainInstance(instance, apply_files, token, domain_code);
  if (!create_result.ok) {
    if (PrintAccountArrearsBlock(create_result.backend_result)) {
      return 1;
    }
    output::PrintError("调用后端接口失败: 创建安全域实例");
    return 1;
  }
  if (create_result.instance_code.empty()) {
    output::PrintError("后端未返回instanceCode，无法写入本地实例");
    return 1;
  }
  instance.instance_code = create_result.instance_code;

  if (!apply_files.empty()) {
    if (create_result.file_list.size() != apply_files.size()) {
      output::PrintError("后端返回的fileList数量与申请文件数量不一致");
      return 1;
    }
    for (size_t i = 0; i < apply_files.size(); ++i) {
      apply_files[i].file_code = create_result.file_list[i].file_code;
    }
    if (!local_acl_files.empty()) {
      local_acl_files.front().file_code = apply_files.front().file_code;
    }
    instance.acl = BuildAclJson(local_acl_files);
    UpdateWhitelistFromAcl(instance, local_acl_files);
  }

  if (!db.SaveDomainInstance(instance)) {
    output::PrintError("创建安全域实例失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域实例创建成功！实例需等待安全域创建者审核。");

  std::vector<std::pair<std::string, std::string>> items = {
      {"实例编号", instance.instance_code},
      {"实例名称", name},
      {"所属安全域", domain_detail->name},
      {"状态", "待审核"},
      {"创建者", ResolveDisplayName(db, current_user)},
      {"磁盘分区", disk_target.device_path},
      {"申请时间", created_at}};
  output::PrintDetailBox("实例详情", items);

  if (!apply_files.empty()) {
    std::cout << std::endl << "应用白名单申请文件列表:" << std::endl;
    for (size_t i = 0; i < apply_files.size(); ++i) {
      const char* role = (i == 0) ? "主程序" : "依赖";
      std::cout << "  " << (i + 1) << ". [" << role << "] " << apply_files[i].file_name << " ("
                << apply_files[i].file_path << ")" << std::endl;
    }
  }

  return 0;
}

void CreateCommand::PrintHelp() const {
  std::cout << "创建安全域实例 (dv instance create)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance create [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  所属安全域名称、安全域编号或公钥 (必填)" << std::endl;
  std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
  std::cout << "  --disk <设备路径>      独立磁盘分区块设备路径 (必填)" << std::endl;
  std::cout << "  --whitelist <路径>     应用白名单主程序路径" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  --disk 必须是磁盘分区的块设备路径（如 /dev/sdb1），且当前未被挂载或占用。"
            << std::endl;
  std::cout << "  设备将作为 LUKS 加密盘使用，加密密钥为安全域私钥。" << std::endl;
  std::cout << "  空白盘会在首次启动实例时自动初始化（luksFormat + ext4）。" << std::endl;
  std::cout << "  启动实例时会自动解锁加密盘并挂载到 /mnt/<实例编号>。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" --disk /dev/sdb1"
            << std::endl;
  std::cout << "  dv instance create -d \"财务域\" -n \"财务实例\" --disk /dev/sdc1 "
               "--whitelist /usr/bin/ls"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeCreateCommand() {
  return std::make_unique<CreateCommand>();
}

int Create(const CommandOptions& options) {
  return CreateCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
