#include <QFileInfo>
#include <iostream>
#include <memory>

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

using cli_support::ToQ;
using cli_support::ToStd;

class AddWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "add-whitelist"; }
  const char* Summary() const override { return "添加应用白名单"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AddWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string app_path = options.GetOption("p", options.GetOption("path"));
  const std::string reason = options.GetOption("reason", "");
  const std::string expire_date_option = options.GetOption("expire-date", "");

  if (identifier.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (app_path.empty()) {
    output::PrintError("请提供应用程序路径 (-p 或 --path)");
    return cli_support::kUnknownActionErrorCode;
  }
  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(reason, 500, "申请原因不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }
  if (!options.GetOption("ttl", "").empty()) {
    output::PrintError("--ttl 已废弃，请改用 --expire-date <日期>，如 --expire-date 2026-07-30");
    return cli_support::kUnknownActionErrorCode;
  }
  int64_t expire_date_ms = 0;
  if (!utils::ParseExpireDateToMs(expire_date_option, &expire_date_ms, &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }

  // 规范化可执行文件路径：解开符号链接（如 /usr/bin/python3 -> /usr/bin/python3.8），
  // 使提交/审批/内核白名单里的路径与内核运行时 d_path(exe_file) 一致，否则符号链接程序
  // 会因 strcmp 不等而不被识别为白名单免疫进程。
  const std::string canonical_app_path = utils::CanonicalizePath(app_path);
  const QFileInfo app_info(ToQ(canonical_app_path));
  if (!app_info.exists() || !app_info.isFile()) {
    output::PrintError("应用程序不存在或不是普通文件: " + canonical_app_path);
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto instance = ResolveInstance(runtime, identifier, rc);
  if (!instance.has_value()) {
    return rc;
  }
  if (!EnsureInstanceCreator(runtime, *instance, "修改应用白名单")) {
    return cli_support::kPermissionErrorCode;
  }
  if (!EnsureInstanceRunning(*instance, "添加应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }
  // 白名单最终要落到该实例的内核域上，而内核域是挂载时才建立的。盘不在本机时
  // 提交只会往后端记一条永远进不了内核的申请，用户却以为已经生效。
  if (!EnsureInstanceLocallyAvailable(*instance, "添加应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }

  const bridge::OpResult result = runtime.bridge.AddWhitelistToInstance(
      instance->instance_code, ToQ(canonical_app_path), expire_date_ms);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("已提交应用白名单申请: " + canonical_app_path);
  if (canonical_app_path != app_path) {
    output::PrintInfo("已将 \"" + app_path + "\" 解析为真实程序路径: " + canonical_app_path);
  }
  output::PrintInfo("授权期限: " + utils::FormatExpireDate(expire_date_ms));
  output::PrintInfo("申请需等待安全域创建者审核。");
  return 0;
}

void AddWhitelistCommand::PrintHelp() const {
  std::cout << "添加应用白名单 (dv instance add-whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance add-whitelist <实例编号> -p <应用路径> "
               "[--expire-date <日期>] [--reason <原因>]"
            << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -p, --path <路径>     应用程序主程序路径 (必填，自动解析动态依赖)" << std::endl;
  std::cout << "  --expire-date <日期>  授权截止日期，不填为永久。支持 2026-07-30 与" << std::endl;
  std::cout << "                        2026/07/30 两种写法，当日 23:59:59 (UTC+8) 前有效"
            << std::endl;
  std::cout << "  --reason <原因>       申请原因 (最多500字符)" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 日期一律按 UTC+8 解释，与本机时区无关（与后端存储时区一致）。" << std::endl;
  std::cout << "      是否到期由服务端时钟裁决，修改本机时间或重启都不会延长。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeAddWhitelistCommand() {
  return std::make_unique<AddWhitelistCommand>();
}

}  // namespace instance_commands
