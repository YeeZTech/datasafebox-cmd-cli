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

class DeleteInstanceCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "delete"; }
  const char* Summary() const override { return "删除安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int DeleteInstanceCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  bool force = options.force;

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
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
    output::PrintError("只有实例创建者才能删除实例");
    return 4;
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
  }

  const std::string effective_status = ResolveDeleteEffectiveStatus(db, api, token, *instance);
  const bool should_format = (effective_status == "运行中");

  storage::DiskPartitionTarget format_target;
  bool format_target_ready = false;
  std::vector<std::string> cleanup_warnings;
  auto append_cleanup_warning = [&](const std::string& warning) {
    cleanup_warnings.push_back(warning);
  };
  if (should_format) {
    std::string format_target_error;
    format_target_ready = ctx.disk.ResolveStandalonePartitionTarget(
        instance->disk_partition, format_target, format_target_error);
    if (!format_target_ready) {
      if (!force) {
        output::PrintError("删除实例失败：无法确认待格式化设备。原因: " + format_target_error);
        return 1;
      }
      append_cleanup_warning("无法确认待格式化设备，本地磁盘未清理。原因: " + format_target_error);
    }
  }

  if (!force) {
    std::cout << std::endl;
    if (should_format) {
      output::PrintWarning("删除安全域实例后，实例内的所有数据将无法恢复。");
    }
    if (!output::Confirm("确认删除实例 \"" + instance->name + "\"？", false)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  if (should_format && format_target_ready) {
    std::cout << std::endl;
    output::PrintWarning("删除实例会卸载并格式化对应磁盘分区，所有数据将无法恢复。");
    output::PrintDetailBox(
        "格式化确认",
        {{"实例名称", instance->name},
         {"实例路径", instance->disk_partition},
         {"挂载点", format_target.mount_point.empty() ? "未挂载" : format_target.mount_point},
         {"设备路径", format_target.device_path},
         {"目标文件系统", "ext4"}});
    output::PrintInfo("请输入以下设备路径以确认格式化：");
    output::PrintInfo(format_target.device_path);
    if (!utils::ConfirmExactInput("设备路径", format_target.device_path)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string instance_code = instance->instance_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instance/delete");
      return 1;
    }
    if (!api.DeleteDomainInstance(token, instance_code, &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 删除实例");
      return 1;
    }
  }

  bool device_formatted = false;
  if (should_format) {
    const bool best_effort_cleanup = force;
    int trammel_domain_id = ParseTrammelDomainId(instance->extra);
    if (trammel_domain_id > 0) {
      std::string trammel_error;
      if (!ctx.trammel.RemoveDomain(trammel_domain_id, trammel_error)) {
        if (!best_effort_cleanup) {
          output::PrintError("删除实例失败：内核移除安全域失败。原因: " + trammel_error);
          return 1;
        }
        append_cleanup_warning("内核安全域未完全清理。原因: " + trammel_error);
      }
    } else {
      if (!best_effort_cleanup) {
        output::PrintError("删除实例失败：实例处于运行中，但未找到内核domain_id。");
        return 1;
      }
      append_cleanup_warning("未找到有效的 trammel_domain_id，内核安全域可能残留。");
    }

    if (format_target_ready) {
      std::string unmount_error;
      bool unmounted_ok = true;
      if (!format_target.mount_point.empty()) {
        unmounted_ok = ctx.disk.UnmountMountPoint(format_target.mount_point, unmount_error);
      }
      std::string luks_close_error;
      bool luks_closed_ok = true;
      if (unmounted_ok &&
          utils::FileExists(storage::LuksMapperPathForInstance(instance->instance_code))) {
        luks_closed_ok = ctx.disk.CloseLuksMapping(
            storage::LuksMapperNameForInstance(instance->instance_code), luks_close_error);
      }
      if (!unmounted_ok) {
        if (!best_effort_cleanup) {
          output::PrintError(
              "删除实例失败：卸载实例挂载点失败。后端实例可能已删除，本地分区未完成清理。原因: " +
              unmount_error);
          return 1;
        }
        append_cleanup_warning("卸载实例挂载点失败，挂载点未卸载，已跳过格式化。原因: " +
                               unmount_error);
      } else if (!luks_closed_ok) {
        if (!best_effort_cleanup) {
          output::PrintError(
              "删除实例失败：关闭加密盘映射失败。后端实例可能已删除，本地分区未完成清理。原因: " +
              luks_close_error);
          return 1;
        }
        append_cleanup_warning("关闭加密盘映射失败，已跳过格式化。原因: " + luks_close_error);
      } else {
        std::string mkfs_error;
        if (!ctx.disk.FormatDeviceExt4(format_target.device_path, mkfs_error)) {
          if (!best_effort_cleanup) {
            output::PrintError(
                "删除实例失败：格式化实例磁盘分区失败。后端实例可能已删除，本地分区未完成清理。原因"
                ": " +
                mkfs_error);
            return 1;
          }
          append_cleanup_warning("格式化实例磁盘分区失败，磁盘未格式化。原因: " + mkfs_error);
        } else {
          device_formatted = true;
        }
      }
    }
  }

  if (!db.DeleteInstanceByCode(instance->instance_code)) {
    output::PrintError("删除实例失败");
    return 1;
  }

  std::cout << std::endl;
  if (should_format && device_formatted) {
    output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已删除，设备 \"" +
                         format_target.device_path + "\" 已格式化为 ext4。");
  } else if (should_format) {
    output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已删除。");
  } else {
    output::PrintSuccess("安全域实例 \"" + instance->name + "\" 已删除，未格式化对应磁盘。");
  }
  if (!cleanup_warnings.empty()) {
    output::PrintWarning("实例已删除，但本地清理未完成。");
    for (const auto& warning : cleanup_warnings) {
      output::PrintWarning(warning);
    }
  }

  return 0;
}

void DeleteInstanceCommand::PrintHelp() const {
  std::cout << "删除安全域实例 (dv instance delete)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance delete <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --force  "
               "跳过删除确认；运行中实例仍需输入设备路径确认格式化，本地清理失败时仍删除实例并告警"
            << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  运行中的实例会卸载、关闭加密盘映射并格式化对应块设备；"
               "非运行中的实例只删除实例记录，不格式化磁盘。"
            << std::endl;
  std::cout << "  删除运行中实例前会要求输入待格式化设备路径，必须与提示内容完全一致。"
            << std::endl;
  std::cout
      << "  使用 --force "
         "时，若后端删除成功但本地卸载、格式化或内核清理失败，实例记录仍会删除，并输出残留警告。"
      << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance delete \"开发实例1\"" << std::endl;
  std::cout << "  dv instance delete \"开发实例1\" --force" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeDeleteInstanceCommand() {
  return std::make_unique<DeleteInstanceCommand>();
}

int DeleteInstance(const CommandOptions& options) {
  return DeleteInstanceCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
