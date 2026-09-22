#include <QFileInfo>
#include <iostream>
#include <memory>

#include "bridge/argv_whitelist_input.h"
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
  // 和添加同一道关：移除要同步删掉内核条目，而内核域只在盘挂在本机时才存在。
  // 盘不在本机就放行，等于告诉用户已经移除，而本地内核条目原封不动。
  if (!EnsureInstanceLocallyAvailable(*instance, "移除应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }

  // 把应用路径/名称解析为后端 fileCode（取自本地 acl 申请文件）。
  // 兼容三种输入：规范化真实路径（命中新条目，如 /usr/bin/python3.8）、原始符号链接路径
  //（命中历史遗留条目，如 /usr/bin/python3）、以及应用名（如 python3.8）。
  const QString target = ToQ(app_path);
  const QString canonical_target = ToQ(utils::CanonicalizePath(app_path));
  // 同一个可执行文件现在可以有多条白名单，每条对应一个命令行，所以按路径匹配
  // 可能命中多条；`--` 给出的命令行用来消歧。
  QString wanted_cmdline;
  if (options.HasTrailingArgs()) {
    dscc::ArgvWhitelistSpec wanted;
    for (const std::string& argument : options.trailing_args) {
      wanted.argv.push_back(ToQ(argument));
    }
    wanted_cmdline = bridge::FormatCommandLine(wanted);
  }

  QList<dscc::InstanceApplyFileInfo> candidates;
  for (const dscc::InstanceApplyFileInfo& file : instance->instance_apply_files) {
    if (file.file_path != canonical_target && file.file_path != target &&
        QFileInfo(file.file_path).fileName() != target) {
      continue;
    }
    if (!wanted_cmdline.isEmpty() && bridge::FormatCommandLine(file.argv_spec) != wanted_cmdline) {
      continue;
    }
    candidates.push_back(file);
  }

  if (candidates.isEmpty()) {
    output::PrintError(wanted_cmdline.isEmpty()
                           ? ("应用 \"" + app_path + "\" 不在应用白名单中")
                           : ("该命令行不在应用白名单中: " + ToStd(wanted_cmdline)));
    return cli_support::kNotFoundErrorCode;
  }
  if (candidates.size() > 1) {
    output::PrintError("应用 \"" + app_path + "\" 有 " + std::to_string(candidates.size()) +
                       " 条白名单，请用 `--` 给出要移除的那条完整命令行");
    TablePrinter table;
    table.SetHeaders({"#", "文件编号", "命令行"});
    int index = 1;
    for (const dscc::InstanceApplyFileInfo& file : candidates) {
      table.AddRow({std::to_string(index++), ToStd(file.file_code),
                    file.argv_spec.IsEmpty() ? ("(按路径授权) " + ToStd(file.file_path))
                                             : ToStd(bridge::FormatCommandLine(file.argv_spec))});
    }
    table.Print();
    return cli_support::kUnknownActionErrorCode;
  }
  const QString file_code = candidates.front().file_code;
  if (file_code.isEmpty()) {
    output::PrintError("该白名单条目还没有拿到后端文件编号，请稍后重试");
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
  std::cout << "      dv instance remove-whitelist <实例编号> -p <应用路径> -- <程序> [参数...]"
            << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -p, --path <路径>  要移除的应用程序路径或名称 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 会同步移除内核应用白名单（需实例处于运行中）。" << std::endl;
  std::cout << "      同一个程序可以有多条按命令行授权的白名单；此时用 `--` 给出" << std::endl;
  std::cout << "      要移除的那一条完整命令行来消歧。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeRemoveWhitelistCommand() {
  return std::make_unique<RemoveWhitelistCommand>();
}

}  // namespace instance_commands
