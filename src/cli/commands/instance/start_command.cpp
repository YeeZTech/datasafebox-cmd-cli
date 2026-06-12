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

class StartCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "start"; }
  const char* Summary() const override { return "启动安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int StartCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  bool force = options.force;

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }
  if (options.HasOption("domain-key")) {
    output::PrintError("参数 --domain-key 已不再支持，请直接执行 dv instance start");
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
    output::PrintError("只有实例创建者才能启动实例");
    return 4;
  }

  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  if (instance->status != "已授权") {
    if (instance->status == "待审核") {
      output::PrintError("实例尚未审核通过，请等待安全域创建者审核");
    } else if (instance->status == "运行中") {
      output::PrintInfo("实例已经在运行中。");
      return 0;
    } else {
      output::PrintError("实例当前状态为 \"" + instance->status + "\"，无法启动");
    }
    return 7;
  }

  std::cout << std::endl;
  std::cout << "正在启动安全域实例..." << std::endl;

  std::vector<std::pair<std::string, std::string>> confirm_items = {
      {"实例名称", instance->name},
      {"所属安全域", domain_detail->name},
      {"路径", instance->disk_partition},
      {"当前状态", instance->status}};
  output::PrintDetailBox("启动确认", confirm_items);

  if (!force) {
    if (!output::Confirm("确认启动实例？", false)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
  }
  std::string instance_code = instance->instance_code;
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法调用 /api/instance/detail");
    return 1;
  }
  if (token.empty()) {
    output::PrintError("未获取到token，无法调用 /api/instance/detail");
    return 1;
  }

  auto detail_result = api.DetailDomainInstance(token, instance_code);
  if (!detail_result.ok) {
    output::PrintError("调用后端接口失败: 获取实例详情");
    return 1;
  }
  if (detail_result.encrypted_domain_pri_key.empty()) {
    output::PrintError("获取实例详情失败: 缺少 encryptedDomainPriKey");
    return 1;
  }
  if (domain_detail->domain_code.empty()) {
    output::PrintError("解密转发私钥失败: 安全域缺少domainCode");
    return 1;
  }
  if (domain_detail->creator.empty()) {
    std::string refresh_error;
    if (!DomainKeyService(db, api).EnsureDomainCreatorForForwardedSkey(
            token, current_user, domain_detail.get(), refresh_error)) {
      output::PrintError("解密转发私钥失败: " + refresh_error);
      return 1;
    }
  }

  std::string auth_user_id;
  std::string resolve_error;
  if (!DomainKeyService::ResolveDomainCreatorAuthUserId(*domain_detail, auth_user_id,
                                                        resolve_error)) {
    output::PrintError("查询安全域创建者失败: " + resolve_error);
    return 1;
  }

  std::string runtime_private_key_hex;
  std::string decrypt_error;
  if (!DomainKeyService::DecryptForwardedSkeyToPrivateKeyHex(detail_result.encrypted_domain_pri_key,
                                                             auth_user_id, runtime_private_key_hex,
                                                             decrypt_error)) {
    output::PrintError("解析 encryptedDomainPriKey 失败: " + decrypt_error);
    return 1;
  }
  InstanceMountState mount_state;
  std::string mount_error;
  if (!ctx.disk.MountInstanceDevice(instance->disk_partition, instance->instance_code,
                                    runtime_private_key_hex, mount_state, mount_error)) {
    output::PrintError("启动实例失败：解锁并挂载实例加密盘失败。原因: " + mount_error);
    return 1;
  }
  const std::string& instance_mount_point = mount_state.mount_point;
  auto rollback_mount = [&]() {
    if (mount_state.mounted_here) {
      std::string unmount_error;
      if (!ctx.disk.UnmountMountPoint(instance_mount_point, unmount_error)) {
        output::PrintWarning("回滚卸载实例挂载点失败: " + unmount_error);
      }
    }
    if (mount_state.opened_here) {
      std::string close_error;
      if (!ctx.disk.CloseLuksMapping(mount_state.mapper_name, close_error)) {
        output::PrintWarning("回滚关闭加密盘映射失败: " + close_error);
      }
    }
  };

  int trammel_domain_id = 0;
  std::string trammel_add_error;
  if (!ctx.trammel.AddDomain(instance_mount_point, trammel_domain_id, trammel_add_error)) {
    rollback_mount();
    output::PrintError("启动实例失败：内核注册安全域失败。原因: " + trammel_add_error);
    return 1;
  }
  auto rollback_start = [&]() {
    std::string trammel_error;
    ctx.trammel.RemoveDomain(trammel_domain_id, trammel_error);
    rollback_mount();
  };

  // Direct API call to /api/instance/run
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    if (token.empty()) {
      rollback_start();
      output::PrintError("未获取到token，无法调用 /api/instance/run");
      return 1;
    }
    if (!api.RunDomainInstance(token, instance_code, &backend_result)) {
      rollback_start();
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 启动实例");
      return 1;
    }
  }

  // Update status and persist kernel domain_id
  instance->status = "运行中";
  if (trammel_domain_id > 0) {
    instance->extra = WithTrammelDomainId(instance->extra, trammel_domain_id);
  }
  instance->extra = WithForwardedSkey(instance->extra, detail_result.encrypted_domain_pri_key);
  if (mount_state.luks_formatted) {
    // First start initialized the LUKS container; record its UUID as the stable volume identity.
    std::string resolved_device;
    if (utils::ResolveRealPath(instance->disk_partition, resolved_device)) {
      std::string new_volume_id;
      long long new_volume_size = 0;
      if (utils::GetBlockDeviceVolumeInfo(resolved_device, new_volume_id, new_volume_size) &&
          !new_volume_id.empty()) {
        instance->volume_id = new_volume_id;
        instance->volume_size = new_volume_size;
      }
    }
  }
  if (!db.SaveDomainInstance(*instance)) {
    rollback_start();
    output::PrintError("启动实例失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已启动！");
  std::cout << "状态: 运行中" << std::endl;
  std::cout << "挂载点: " << instance_mount_point << std::endl;

  return 0;
}

void StartCommand::PrintHelp() const {
  std::cout << "启动安全域实例 (dv instance start)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance start <实例名称或编号> [--force]" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 启动时会调用 /api/instance/detail 获取 encryptedDomainPriKey，"
               "并在内存中解密为安全域私钥。"
            << std::endl;
  std::cout << "说明: 若实例详情缺少 encryptedDomainPriKey，则启动失败。" << std::endl;
  std::cout << "说明: 启动时会用安全域私钥解锁实例 LUKS 加密盘（空白盘首次启动自动初始化），"
               "并挂载到 /mnt/<实例编号>；设备已被挂载或占用时启动失败。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "注意: 只有状态为\"已授权\"的实例才能启动。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance start \"开发实例1\"" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeStartCommand() {
  return std::make_unique<StartCommand>();
}

int Start(const CommandOptions& options) {
  return StartCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
