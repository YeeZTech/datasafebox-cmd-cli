#include <QDir>
#include <QFileInfo>
#include <QThread>
#include <iostream>
#include <memory>
#include <optional>

#include "bridge/argv_whitelist_input.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "utils/expire_date.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace instance_commands {
namespace {

// 未指定 --expire-date 时的默认授权期限。
constexpr int kDefaultExpireDays = 60;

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
                                 const std::string& name, const std::string& source, bool directory,
                                 const std::string& whitelist, int64_t expire_date_ms) {
  constexpr int kPollIntervalMs = 2000;
  constexpr int kMaxWaitMs = 120 * 1000;

  std::cout << std::endl;
  output::PrintSuccess("安全域实例创建成功！典枢安全域由后端自动授权，无需手动审核。");
  if (!whitelist.empty()) {
    output::PrintInfo("已提交应用白名单申请: " + whitelist);
  }

  // 挂载点由守护进程随实例数据下发（按 CoreLib 的命名约定算出），不在这里拼。
  QString mount_point;
  const auto make_box = [&](const char* status_text,
                            bool with_mount) -> std::vector<std::pair<std::string, std::string>> {
    std::vector<std::pair<std::string, std::string>> items = {
        {"实例编号", ToStd(instance_code)},
        {"实例名称", name},
        {"所属安全域", ToStd(domain.domain_name)},
        {"状态", status_text},
        {"创建者", ResolveDisplayName(runtime, runtime.session.user_id)},
        {directory ? "配置目录（无加密）" : "磁盘分区", source},
        {"授权期限", utils::FormatExpireDate(expire_date_ms)}};
    if (with_mount) {
      items.push_back({directory ? "配置目录" : "挂载点", ToStd(mount_point)});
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

  // Backend running state does not prove this boot owns an active domain.
  // Idempotent start also restores directory access control (mounted stays false).
  {
    std::cout << (directory ? "授权完成，正在启用目录本机访问控制（无 LUKS 加密）..."
                            : "授权完成，正在自动启动安全域实例（解锁并挂载加密盘）...")
              << std::endl;
    const bridge::OpResult start = runtime.bridge.StartInstance(instance_code);
    if (!start.ok) {
      output::PrintError(ToStd(start.error));
      output::PrintInfo("实例已授权，可稍后重试 dv instance start " + ToStd(instance_code));
      return cli_support::kGeneralErrorCode;
    }
  }

  // 启动后重新取一次：挂载点此刻才真正存在。
  if (const auto started = runtime.bridge.DetailInstance(instance_code); started.has_value()) {
    mount_point = started->mount_point;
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
  const bool directory = options.HasOption("path");
  std::string directory_path = options.GetOption("path");
  // Check presence, not only values: --disk= --path=/data is also invalid.
  if (options.HasOption("disk") == directory) {
    output::PrintError("必须且只能指定 --disk <分区> 或 --path <现有目录>，不可同时指定");
    return cli_support::kUnknownActionErrorCode;
  }
  if (options.HasOption("storage-mode") || options.HasOption("storageMode") ||
      options.HasOption("storage_mode")) {
    output::PrintError("请用 --disk 或 --path 选择存储模式，不支持 --storage-mode/--storageMode");
    return cli_support::kUnknownActionErrorCode;
  }
  if (directory) {
    const QFileInfo root(ToQ(directory_path));
    if (directory_path.empty() || directory_path.find(char(0)) != std::string::npos ||
        !root.isAbsolute() || !root.isDir()) {
      output::PrintError("--path 必须是已存在的绝对目录路径，不会自动创建目录");
      return cli_support::kUnknownActionErrorCode;
    }
    directory_path = ToStd(root.canonicalFilePath());
    if (directory_path.empty() || directory_path == "/") {
      output::PrintError("--path 不允许使用根目录 /，且必须能解析为现有目录");
      return cli_support::kUnknownActionErrorCode;
    }
  } else if (ToQ(disk).trimmed().isEmpty() || disk == "true") {
    output::PrintError("--disk 必须提供非空磁盘分区块设备路径");
    return cli_support::kUnknownActionErrorCode;
  }
  std::string whitelist = options.GetOption("whitelist", "");
  const std::string expire_date_option = options.GetOption("expire-date", "");

  // `--` 之后的命令行把随实例下发的白名单收紧到这一条命令行，与
  // `dv instance add-whitelist` 同一套规则。
  dscc::ArgvWhitelistSpec argv_spec;
  if (options.HasTrailingArgs()) {
    bridge::ArgvWhitelistInput argv_input;
    argv_input.argv = options.trailing_args;
    argv_input.allow_extra_args = !options.GetOption("allow-extra-args", "").empty();
    argv_input.exec_path_override = whitelist;
    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(argv_input);
    if (!parse.ok) {
      output::PrintError(parse.error);
      return cli_support::kUnknownActionErrorCode;
    }
    argv_spec = parse.spec;
    whitelist = parse.exec_path;
    for (const int index : parse.relative_path_indexes) {
      output::PrintWarning("第 " + std::to_string(index) + " 个参数 \"" +
                           ToStd(argv_spec.argv.at(index)) +
                           "\" 是个已存在的文件，但写的是相对路径，因此**未**按内容锁定。"
                           "改成绝对路径并以同样的写法启动程序才能把它一并纳入授权。");
    }
  }

  if (domain_id.empty()) {
    output::PrintError("请提供所属安全域 (-d 或 --domain)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (name.empty()) {
    output::PrintError("请提供实例名称 (-n 或 --name)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (!options.GetOption("whitelist-ttl", "").empty()) {
    output::PrintError(
        "--whitelist-ttl 已废弃，请改用 --expire-date <日期>，它同时作为实例与随附白名单的期限");
    return cli_support::kUnknownActionErrorCode;
  }
  std::string validation_error;
  int64_t expire_date_ms = 0;
  if (!utils::ParseExpireDateToMs(expire_date_option, &expire_date_ms, &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }

  if (directory) {
    output::PrintWarning(
        "目录模式仅提供本机 trammel 访问控制，不创建 LUKS "
        "盘、不提供静态加密，安全性弱于加密分区。");
    output::PrintWarning(
        "不控制 NAS 服务器、其他客户端、启用前已存在的树外硬链接/挂载别名或底层裸设备访问；"
        "启用过程不保证一致性快照。");
    if (!options.force) {
      if (!utils::IsInteractiveStdin()) {
        output::PrintError("目录模式的较弱安全性需要确认；非交互环境请显式使用 --force");
        return cli_support::kUnknownActionErrorCode;
      }
      if (!output::Confirm("确认仅为现有目录配置本机访问控制（不加密、不修改原目录数据）？")) {
        output::PrintInfo("操作已取消。");
        return 0;
      }
    }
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
  // 按状态**枚举**判定，不按展示文案——文案是给人看的，改一次措辞就会静默改掉
  // 这里的业务判定。IsDomainInactive 与原先的 `StatusText != "运行中"` 等价
  // （已关闭 或 创建失败），但不再依赖那串中文。
  if (bridge::IsDomainInactive(*domain)) {
    output::PrintError("安全域 \"" + ToStd(domain->domain_name) + "\" 不在运行状态，无法创建实例");
    return cli_support::kInvalidStateErrorCode;
  }

  // 上一次创建失败留下的 TMP_I 占位记录会一直躺在本地库里。不拦的话每重试一次
  // 就再攒一条，同名/同盘的垃圾记录越堆越多——同 dv domain create 用同名检查把
  // 失败的 TMP_D 挡在门外。这里只针对创建失败的记录，不给正常实例引入新的命名约束。
  if (!EnsureNoCreateFailedConflict(runtime, domain->domain_code, name, disk, &rc)) {
    return rc;
  }

  // 未指定截止日期时不落到"永久"，而是给一个 60 天的默认期限并让用户确认——实例授权
  // 是长期有效的权限，默认无限期比默认有期限危险得多。
  if (expire_date_option.empty()) {
    expire_date_ms = utils::ExpireDateFromToday(kDefaultExpireDays);
    const std::string deadline = utils::FormatExpireDate(expire_date_ms);
    if (options.force) {
      output::PrintInfo("未指定 --expire-date，采用默认授权期限: " + deadline);
    } else if (!utils::IsInteractiveStdin()) {
      // 非交互环境下不能阻塞等输入，也不该替用户默默接受一个他没看到的期限。
      output::PrintError("未指定 --expire-date，默认授权期限 " + deadline +
                         " 需要确认；当前为非交互环境，请显式传 --expire-date <日期> 或 --force");
      return cli_support::kUnknownActionErrorCode;
    } else {
      output::PrintDetailBox("授权期限确认",
                             {{"实例名称", name},
                              {"所属安全域", ToStd(domain->domain_name)},
                              {"授权期限", deadline},
                              {"说明", "未指定 --expire-date，将采用默认 60 天授权期限"}});
      if (!output::Confirm("是否以该授权期限创建安全域实例？")) {
        output::PrintInfo("操作已取消。可用 --expire-date <日期> 指定其它期限。");
        return 0;
      }
    }
  }

  dscc::InstanceInfo info;
  info.domain_code = domain->domain_code;
  info.instance_name = ToQ(name).trimmed();
  info.storage_mode = directory ? dscc::InstanceStorageMode::kDirectory
                                : dscc::InstanceStorageMode::kEncryptedDevice;
  info.disk_partition = directory ? QString() : ToQ(disk).trimmed();
  info.directory_path = directory ? ToQ(directory_path) : QString();
  info.creator_user_id = runtime.session.user_id;

  QString instance_code;
  const bridge::OpResult result = runtime.bridge.CreateInstance(
      info, ToQ(whitelist), expire_date_ms, argv_spec, &instance_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  // 典枢安全域(domainType=2)：后端自动授权 + 客户端自动启动，同步等待并输出进度。
  if (domain->domain_type == bridge::kDomainTypeDianshu) {
    return WaitDianshuAuthorizeAndStart(runtime, instance_code, *domain, name,
                                        directory ? directory_path : disk, directory, whitelist,
                                        expire_date_ms);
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
      {directory ? "配置目录（无加密）" : "磁盘分区", directory ? directory_path : disk},
      {"授权期限", utils::FormatExpireDate(expire_date_ms)}};
  output::PrintDetailBox("实例详情", items);
  if (!whitelist.empty()) {
    output::PrintInfo(
        "已提交应用白名单申请: " +
        (argv_spec.IsEmpty() ? whitelist : ToStd(bridge::FormatCommandLine(argv_spec))));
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
  std::cout << "  --disk <设备路径>      独立磁盘分区，使用 LUKS 加密（与 --path 二选一）"
            << std::endl;
  std::cout << "  --path <现有绝对目录>  仅配置目录本机访问控制，不加密（与 --disk 二选一）"
            << std::endl;
  std::cout << "  --whitelist <路径>     应用白名单主程序路径" << std::endl;
  std::cout << "  -- <程序> [参数...]    把随附白名单收紧到这一条命令行（细粒度授权，" << std::endl;
  std::cout << "                         与 dv instance add-whitelist 同一套规则）" << std::endl;
  std::cout << "  --allow-extra-args     允许进程在授权的命令行之后追加参数" << std::endl;
  std::cout << "  --expire-date <日期>   授权截止日期，支持 2026-07-30 与 2026/07/30 两种"
            << std::endl;
  std::cout << "                         写法，当日 23:59:59 (UTC+8) 前有效。不填则默认"
            << std::endl;
  std::cout << "                         60 天，并进入交互确认" << std::endl;
  std::cout << "  --force                跳过授权期限及目录较弱安全性确认" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  --disk 必须是磁盘分区的块设备路径（如 /dev/sdb1），且当前未被挂载或占用。"
            << std::endl;
  std::cout << "  设备将作为 LUKS 加密盘使用，空白盘会在首次启动实例时自动初始化。" << std::endl;
  std::cout << "  --path 支持普通目录及已挂载 NFS/CIFS 目录；必须已存在，可非空，不创建或挂载。"
            << std::endl;
  std::cout << "  目录模式需要支持目录访问控制（TRAMMEL_ABI_DIRECTORY_ACCESS，ABI 6）的内核模块，"
               "不提供 LUKS 静态加密。"
            << std::endl;
  std::cout << "  NFS 目录另需受保护 NFS 单挂载与挂载查询能力"
               "（TRAMMEL_ABI_NFS_SINGLE_MOUNT，ABI 8）；已有重复挂载/bind 别名会拒绝。"
            << std::endl;
  std::cout << "  不控制 NAS 服务器/其他客户端、既有树外硬链接或裸设备，不保证启用快照。"
            << std::endl;
  std::cout << "  非 NFS 存储的既有挂载别名不在 NFS 单挂载检查范围内。" << std::endl;
  std::cout << "  典枢安全域的实例由后端自动授权并自动启动，本命令会同步等待至实例进入运行中。"
            << std::endl;
  std::cout << "  --expire-date 同时作为实例与随附应用白名单的授权期限（后端以同一值记录两者）。"
            << std::endl;
  std::cout << "  日期一律按 UTC+8 解释，与本机时区无关（与后端存储时区一致）。" << std::endl;
  std::cout << "  是否到期由服务端时钟裁决，修改本机时间或重启都不会延长。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance create -d DOM_xxx -n \"开发实例1\" --disk /dev/sdb1" << std::endl;
  std::cout << "  dv instance create -d DOM_xxx -n \"现有目录\" --path /srv/existing-data --force"
            << std::endl;
  std::cout << "  dv instance create -d DOM_yyy -n \"财务实例\" --disk /dev/sdc1 "
               "--whitelist /usr/bin/ls --expire-date 2026-07-30"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeCreateCommand() {
  return std::make_unique<CreateCommand>();
}

}  // namespace instance_commands
