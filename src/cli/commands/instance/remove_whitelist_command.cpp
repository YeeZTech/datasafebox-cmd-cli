#include <QFileInfo>
#include <iostream>
#include <memory>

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

class RemoveWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "remove-whitelist"; }
  const char* Summary() const override { return "移除应用白名单"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int RemoveWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string app_path = options.GetOption("p", options.GetOption("path"));

  if (identifier.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (app_path.empty()) {
    output::PrintError("请提供应用程序路径或名称 (-p 或 --path)");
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
  if (!EnsureInstanceRunning(*instance, "移除应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }

  // 把应用路径/名称解析为后端 fileCode（取自本地 acl 申请文件）。
  // 兼容三种输入：规范化真实路径（命中新条目，如 /usr/bin/python3.8）、原始符号链接路径
  //（命中历史遗留条目，如 /usr/bin/python3）、以及应用名（如 python3.8）。
  const QString target = ToQ(app_path);
  const QString canonical_target = ToQ(utils::CanonicalizePath(app_path));
  QString file_code;
  for (const dscc::InstanceApplyFileInfo& file : instance->instance_apply_files) {
    if (file.file_path == canonical_target || file.file_path == target ||
        QFileInfo(file.file_path).fileName() == target) {
      file_code = file.file_code;
      break;
    }
  }
  if (file_code.isEmpty()) {
    output::PrintError("应用 \"" + app_path + "\" 不在应用白名单中");
    return cli_support::kNotFoundErrorCode;
  }

  const bridge::OpResult result =
      runtime.bridge.RemoveWhitelistFromInstance(instance->instance_code, file_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("已移除应用白名单: " + app_path);
  return 0;
}

void RemoveWhitelistCommand::PrintHelp() const {
  std::cout << "移除应用白名单 (dv instance remove-whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance remove-whitelist <实例编号> -p <应用路径或名称>" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -p, --path <路径>  要移除的应用程序路径或名称 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 会同步移除内核应用白名单（需实例处于运行中）。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeRemoveWhitelistCommand() {
  return std::make_unique<RemoveWhitelistCommand>();
}

}  // namespace instance_commands
