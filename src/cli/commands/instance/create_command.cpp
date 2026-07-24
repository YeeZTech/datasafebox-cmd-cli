#include <QThread>
#include <iostream>
#include <memory>
#include <optional>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace instance_commands {
namespace {

using cli_support::ResolveDisplayName;
using cli_support::ToQ;
using cli_support::ToStd;

// 典枢安全域(domainType=2)实例创建后的收尾：同步等待后端(DSBoxManager)自动授权，
// 授权完成后自动启动实例（复用 StartInstance：解锁并挂载加密盘 + 内核注册 +
// /api/instance/run），全程输出进度提示。返回命令退出码。
//
// 依赖 dvagentd 既有的周期同步刷新本地实例状态（无需客户端强制同步）。等待约 120s；
// 超时按"仍待审核"优雅返回 0，不视为失败。
int WaitDianshuAuthorizeAndStart(const cli_support::CommandRuntime& runtime,
                                 const QString& instance_code, const dscc::DomainInfo& domain,
                                 const std::string& name, const std::string& disk,
                                 const std::string& whitelist, uint32_t whitelist_ttl_seconds) {
  constexpr int kPollIntervalMs = 2000;
  constexpr int kMaxWaitMs = 120 * 1000;

  std::cout << std::endl;
  output::PrintSuccess("安全域实例创建成功！典枢安全域由后端自动授权，无需手动审核。");
  if (!whitelist.empty()) {
    output::PrintInfo("已提交应用白名单申请: " + whitelist);
    output::PrintInfo("白名单有效期: " + FormatTtlSeconds(whitelist_ttl_seconds) +
                      (whitelist_ttl_seconds == 0 ? "" : "（自审核通过时刻起算）"));
  }

  const auto make_box = [&](const char* status_text,
                            bool with_mount) -> std::vector<std::pair<std::string, std::string>> {
    std::vector<std::pair<std::string, std::string>> items = {
        {"实例编号", ToStd(instance_code)},
        {"实例名称", name},
        {"所属安全域", ToStd(domain.domain_name)},
        {"状态", status_text},
        {"创建者", ResolveDisplayName(runtime, runtime.session.user_id)},
        {"磁盘分区", disk}};
    if (with_mount) {
      items.push_back({"挂载点", "/mnt/" + ToStd(instance_code)});
    }
    return items;
  };

  std::cout << "正在等待后端自动授权" << std::flush;
  uint32_t status = bridge::kInstanceStatusPending;
  bool authorized = false;
  bool rejected = false;
  int waited = 0;
  while (waited < kMaxWaitMs) {
    QThread::msleep(kPollIntervalMs);
    waited += kPollIntervalMs;
    const std::optional<dscc::InstanceInfo> inst = runtime.bridge.DetailInstance(instance_code);
    if (inst.has_value()) {
      status = inst->instance_status;
      if (status == bridge::kInstanceStatusApproved || status == bridge::kInstanceStatusRunning) {
        authorized = true;
        break;
      }
      if (status == bridge::kInstanceStatusRejected) {
        rejected = true;
        break;
      }
    }
    std::cout << "." << std::flush;
  }
  std::cout << std::endl;

  if (rejected) {
    output::PrintError("实例化申请被后端拒绝，无法启动。");
    return cli_support::kGeneralErrorCode;
  }
  if (!authorized) {
    output::PrintWarning("等待后端自动授权超时（约 120 秒），实例当前仍为\"待审核\"。");
    output::PrintInfo(
        "后端完成授权后会由守护进程周期同步刷新，可稍后执行 "
        "dv instance start " +
        ToStd(instance_code) + " 启动，或用 dv instance show 查看状态。");
    output::PrintDetailBox("实例详情", make_box("待审核", false));
    return 0;
  }

  // 已授权（或已运行）：自动启动。
  if (status != bridge::kInstanceStatusRunning) {
    std::cout << "授权完成，正在自动启动安全域实例（解锁并挂载加密盘）..." << std::endl;
    const bridge::OpResult start = runtime.bridge.StartInstance(instance_code);
    if (!start.ok) {
      output::PrintError(ToStd(start.error));
      output::PrintInfo("实例已授权，可稍后重试 dv instance start " + ToStd(instance_code));
      return cli_support::kGeneralErrorCode;
    }
  }

  output::PrintSuccess("安全域实例 \"" + name + "\" 已创建并自动启动，进入运行中状态！");
  output::PrintDetailBox("实例详情", make_box("运行中", true));
  return 0;
}

class CreateCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "create"; }
  const char* Summary() const override { return "创建安全域实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int CreateCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string domain_id = options.GetOption("d", options.GetOption("domain"));
  const std::string name = options.GetOption("n", options.GetOption("name"));
  const std::string disk = options.GetOption("disk");
  const std::string whitelist = options.GetOption("whitelist", "");
  const std::string whitelist_ttl_option = options.GetOption("whitelist-ttl", "");

  if (domain_id.empty()) {
    output::PrintError("请提供所属安全域 (-d 或 --domain)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (name.empty()) {
    output::PrintError("请提供实例名称 (-n 或 --name)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (disk.empty()) {
    output::PrintError("请提供磁盘分区块设备路径 (--disk)");
    return cli_support::kUnknownActionErrorCode;
  }
  uint32_t whitelist_ttl_seconds = 0;
  std::string validation_error;
  if (!ParseTtlOption(whitelist_ttl_option, &whitelist_ttl_seconds, &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }
  if (whitelist.empty() && whitelist_ttl_seconds != 0) {
    output::PrintError("--whitelist-ttl 需要配合 --whitelist 使用");
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto domain = cli_support::ResolveDomain(runtime, domain_id, rc);
  if (!domain.has_value()) {
    return rc;
  }
  if (bridge::DomainStatusText(*domain) != QStringLiteral("运行中")) {
    output::PrintError("安全域 \"" + ToStd(domain->domain_name) + "\" 不在运行状态，无法创建实例");
    return cli_support::kInvalidStateErrorCode;
  }

  dscc::InstanceInfo info;
  info.domain_code = domain->domain_code;
  info.instance_name = ToQ(name).trimmed();
  info.disk_partition = ToQ(disk).trimmed();
  info.creator_user_id = runtime.session.user_id;

  QString instance_code;
  const bridge::OpResult result =
      runtime.bridge.CreateInstance(info, ToQ(whitelist), whitelist_ttl_seconds, &instance_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  // 典枢安全域(domainType=2)：后端自动授权 + 客户端自动启动，同步等待并输出进度。
  if (domain->domain_type == bridge::kDomainTypeDianshu) {
    return WaitDianshuAuthorizeAndStart(runtime, instance_code, *domain, name, disk, whitelist,
                                        whitelist_ttl_seconds);
  }

  // 普通安全域：创建后停在"待审核"，由安全域创建者手动审核、创建者手动 start。
  std::cout << std::endl;
  output::PrintSuccess("安全域实例创建成功！实例需等待安全域创建者审核。");

  std::vector<std::pair<std::string, std::string>> items = {
      {"实例编号", ToStd(instance_code)},
      {"实例名称", name},
      {"所属安全域", ToStd(domain->domain_name)},
      {"状态", "待审核"},
      {"创建者", ResolveDisplayName(runtime, runtime.session.user_id)},
      {"磁盘分区", disk}};
  output::PrintDetailBox("实例详情", items);
  if (!whitelist.empty()) {
    output::PrintInfo("已提交应用白名单申请: " + whitelist);
    output::PrintInfo("白名单有效期: " + FormatTtlSeconds(whitelist_ttl_seconds) +
                      (whitelist_ttl_seconds == 0 ? "" : "（自审核通过时刻起算）"));
  }
  return 0;
}

void CreateCommand::PrintHelp() const {
  std::cout << "创建安全域实例 (dv instance create)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance create [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -d, --domain <安全域编号>  所属安全域编号 (必填)" << std::endl;
  std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
  std::cout << "  --disk <设备路径>      独立磁盘分区块设备路径 (必填)" << std::endl;
  std::cout << "  --whitelist <路径>     应用白名单主程序路径" << std::endl;
  std::cout << "  --whitelist-ttl <有效期>  白名单有效期，不填为永久。纯数字按秒，也可用"
            << std::endl;
  std::cout << "                         s/m/h/d 后缀，如 30m、2h、7d" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  --disk 必须是磁盘分区的块设备路径（如 /dev/sdb1），且当前未被挂载或占用。"
            << std::endl;
  std::cout << "  设备将作为 LUKS 加密盘使用，空白盘会在首次启动实例时自动初始化。" << std::endl;
  std::cout << "  典枢安全域的实例由后端自动授权并自动启动，本命令会同步等待至实例进入运行中。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance create -d DOM_xxx -n \"开发实例1\" --disk /dev/sdb1" << std::endl;
  std::cout << "  dv instance create -d DOM_yyy -n \"财务实例\" --disk /dev/sdc1 "
               "--whitelist /usr/bin/ls"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeCreateCommand() {
  return std::make_unique<CreateCommand>();
}

}  // namespace instance_commands
