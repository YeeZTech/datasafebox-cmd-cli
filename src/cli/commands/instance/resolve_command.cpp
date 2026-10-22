#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>
#include <memory>
#include <optional>
#include <string>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace instance_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

struct ResolveOutput {
  bool resolved = false;
  std::string reason;
  std::string requested_path;
  std::string canonical_path;
  std::string candidate_code;
  std::optional<dscc::InstanceInfo> instance;
  std::optional<dscc::DomainInfo> domain;
  std::string mount_point;
  bool path_is_mount_root = false;
  bool mounted = false;
};

// JSON 输出面向机器消费（典枢客户端）：单行 compact、stdout 最后一行。
void EmitJson(const ResolveOutput& out) {
  QJsonObject obj;
  obj["resolved"] = out.resolved;
  obj["reason"] = ToQ(out.reason);
  obj["requested_path"] = ToQ(out.requested_path);
  obj["canonical_path"] = ToQ(out.canonical_path);
  if (!out.candidate_code.empty()) {
    obj["candidate_instance_code"] = ToQ(out.candidate_code);
  }
  if (out.instance.has_value()) {
    obj["instance_code"] = out.instance->instance_code;
    obj["instance_name"] = out.instance->instance_name;
    obj["instance_status"] = static_cast<int>(out.instance->instance_status);
    obj["domain_code"] = out.instance->domain_code;
    obj["disk_partition"] = out.instance->disk_partition;
    obj["storage_mode"] = out.instance->storage_mode == dscc::InstanceStorageMode::kDirectory
                              ? "directory"
                              : "encrypted_device";
    obj["directory_path"] = out.instance->directory_path;
    obj["access_active"] = out.instance->access_active;
    obj["directory_available"] = out.instance->directory_available;
  }
  if (out.domain.has_value()) {
    obj["domain_name"] = out.domain->domain_name;
    obj["domain_type"] = static_cast<int>(out.domain->domain_type);
  }
  if (!out.mount_point.empty()) {
    obj["mount_point"] = ToQ(out.mount_point);
  }
  obj["path_is_mount_root"] = out.path_is_mount_root;
  obj["mounted"] = out.mounted;
  std::cout << QJsonDocument(obj).toJson(QJsonDocument::Compact).toStdString() << std::endl;
}

void Emit(const ResolveOutput& out, bool json, const std::string& human_message) {
  if (json) {
    EmitJson(out);
    return;
  }
  if (!out.resolved) {
    output::PrintError(human_message);
    return;
  }
  output::PrintDetailBox(
      "路径解析结果",
      {{"路径", out.canonical_path},
       {"安全域实例编号", ToStd(out.instance->instance_code)},
       {"实例名称", ToStd(out.instance->instance_name)},
       {"状态", ToStd(bridge::InstanceStatusText(*out.instance))},
       {"所属安全域", ToStd(out.domain->domain_name)},
       {"安全域编号", ToStd(out.instance->domain_code)},
       {"安全域类型",
        out.domain->domain_type == bridge::kDomainTypeDianshu ? "典枢安全域" : "用户安全域"},
       {"挂载点", out.mount_point},
       {out.instance->storage_mode == dscc::InstanceStorageMode::kDirectory ? "目录（无加密）"
                                                                            : "磁盘分区",
        ToStd(out.instance->storage_mode == dscc::InstanceStorageMode::kDirectory
                  ? out.instance->directory_path
                  : out.instance->disk_partition)}});
}

class ResolveCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "resolve"; }
  const char* Summary() const override { return "解析路径所属的安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ResolveCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string path = options.GetPositionalArg(0);
  if (path.empty()) {
    output::PrintError("请提供要解析的路径");
    return cli_support::kUnknownActionErrorCode;
  }
  const bool json = options.format == "json";

  ResolveOutput out;
  out.requested_path = path;
  out.canonical_path = utils::CanonicalizePath(path);

  // Directory roots have no naming convention. Ask the current-user registry
  // for every path, and never substitute a pathname guess on RPC failure.
  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) return runtime_rc;
  const auto resolution = runtime.bridge.ResolvePath(ToQ(out.canonical_path));
  if (!resolution.has_value()) {
    output::PrintError("无法从守护进程获取实例路径归属");
    return cli_support::kGeneralErrorCode;
  }
  out.canonical_path = ToStd(resolution->canonical_path);
  out.candidate_code = ToStd(resolution->instance_code);
  if (out.candidate_code.empty()) {
    out.reason = "not_instance_path";
    Emit(out, json, "路径不属于当前账号的本机实例根: " + out.canonical_path);
    return cli_support::kNotFoundErrorCode;
  }

  const QString candidate = ToQ(out.candidate_code);
  std::optional<dscc::InstanceInfo> instance = runtime.bridge.DetailInstance(candidate);
  if (!instance.has_value()) {
    // 静默遍历可见安全域兜底（不复用 ResolveInstance：它会打印错误干扰输出）。
    for (const dscc::DomainInfo& domain : runtime.bridge.ListDomains()) {
      for (const dscc::InstanceInfo& item : runtime.bridge.ListInstances(domain.domain_code)) {
        if (item.instance_code == candidate) {
          instance = item;
          break;
        }
      }
      if (instance.has_value()) {
        break;
      }
    }
  }
  if (!instance.has_value()) {
    out.reason = "unknown_instance_mount";
    Emit(out, json,
         "路径形似安全域实例挂载点，但本地没有实例 " + out.candidate_code +
             " 的记录（可能未同步或不属于当前账号可见范围）");
    return cli_support::kNotFoundErrorCode;
  }
  out.instance = instance;
  if (resolution.has_value()) {
    out.mount_point = ToStd(resolution->mount_point);
    out.path_is_mount_root = resolution->is_mount_root;
    out.mounted = resolution->mounted;
  }
  out.domain = runtime.bridge.DetailDomain(instance->domain_code);

  if (!out.domain.has_value() || out.domain->domain_type != bridge::kDomainTypeDianshu) {
    out.reason = "not_dianshu_domain";
    Emit(out, json,
         "实例 " + ToStd(instance->instance_code) + " 属于用户安全域，不是典枢安全域实例");
    return cli_support::kDomainTypeMismatchErrorCode;
  }
  if (instance->instance_status != bridge::kInstanceStatusRunning) {
    out.reason = "instance_not_running";
    Emit(out, json,
         "实例 " + ToStd(instance->instance_code) + " 未运行，请先执行: dv instance start " +
             ToStd(instance->instance_code));
    return cli_support::kInvalidStateErrorCode;
  }
  // 数据卷不在本机（多机登录同一账号，记录是从别的机器同步来的）：路径同样不可
  // 用，但让调用方去 start 是白跑一趟——原因要和"重启后挂载丢失"分开。
  // 已挂载的一律放行：路径此刻就是可用的，locality 怎么判都不该推翻实测结果。
  const bool directory = instance->storage_mode == dscc::InstanceStorageMode::kDirectory;
  const bool active =
      directory ? instance->directory_available && instance->access_active : out.mounted;
  if (!active && !bridge::IsInstanceLocallyAvailable(*instance)) {
    out.reason = "instance_not_on_this_machine";
    Emit(out, json,
         "实例 " + ToStd(instance->instance_code) + " 状态为运行中，但" +
             ToStd(bridge::InstanceLocalityReasonText(*instance)));
    return cli_support::kInvalidStateErrorCode;
  }
  // 状态"运行中"但挂载丢失（机器重启后）：路径此刻不可用，不能当 ok 返回。
  if (!active) {
    out.reason = directory ? "instance_access_inactive" : "instance_not_mounted";
    Emit(out, json,
         "实例 " + ToStd(instance->instance_code) +
             (directory
                  ? " 状态为运行中，但本机访问控制未恢复，请执行: dv instance start "
                  : " 状态为运行中，但挂载未恢复（可能因机器重启），请执行: dv instance start ") +
             ToStd(instance->instance_code));
    return cli_support::kInvalidStateErrorCode;
  }

  out.resolved = true;
  out.reason = "ok";
  Emit(out, json, "");
  return 0;
}

void ResolveCommand::PrintHelp() const {
  std::cout << "解析路径所属的安全域实例 (dv instance resolve)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance resolve <路径> [--format json]" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 判断给定路径是否位于安全域实例的配置根内，输出实例与所属" << std::endl;
  std::cout << "安全域信息（含安全域类型），供典枢客户端等外部程序做导入前校验。" << std::endl;
  std::cout << "JSON 输出为 stdout 最后一行的单行 JSON。" << std::endl;
  std::cout << std::endl;
  std::cout << "退出码:" << std::endl;
  std::cout << "  0  运行中且本机保护已启用的典枢实例路径 (reason=ok)" << std::endl;
  std::cout << "  5  非实例挂载路径 (reason=not_instance_path)，或形似挂载点但本地无记录"
            << std::endl;
  std::cout << "     (reason=unknown_instance_mount)" << std::endl;
  std::cout << "  7  实例存在但未运行 (reason=instance_not_running)，或运行中但挂载未恢复"
            << std::endl;
  std::cout << "     (reason=instance_not_mounted，可执行 dv instance start 恢复)，" << std::endl;
  std::cout << "     或数据盘不在本机 (reason=instance_not_on_this_machine)" << std::endl;
  std::cout << "  8  实例属于用户安全域而非典枢安全域 (reason=not_dianshu_domain)" << std::endl;
  std::cout << "  3  未登录（目录根依赖当前账号的本机绑定，所有路径均需登录解析）" << std::endl;
  std::cout << "  7  目录访问控制未恢复 (reason=instance_access_inactive，mounted 始终为 false)"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance resolve /mnt/INS_xxx --format json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeResolveCommand() {
  return std::make_unique<ResolveCommand>();
}

}  // namespace instance_commands
