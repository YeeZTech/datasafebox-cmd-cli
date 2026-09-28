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

class ExportFileCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "export"; }
  const char* Summary() const override { return "提交文件导出申请"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ExportFileCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string files_str = options.GetOption("f", options.GetOption("files"));
  const std::string reason = options.GetOption("reason", "");

  if (identifier.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (files_str.empty()) {
    output::PrintError("请提供要导出的文件路径 (-f 或 --files)");
    return cli_support::kUnknownActionErrorCode;
  }
  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(reason, 500, "申请原因不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }
  // 导出申请在后端(applyType=2)没有授权期限这一概念——传过去的截止时刻会被直接丢弃。
  // 与其静默忽略，不如明确拒绝，免得使用者以为自己申请到的是一份限时导出权限。
  if (!options.GetOption("ttl", "").empty() || !options.GetOption("expire-date", "").empty()) {
    output::PrintError("文件导出申请没有时限，审核通过后永久有效，请移除 --ttl / --expire-date");
    return cli_support::kUnknownActionErrorCode;
  }

  const std::vector<std::string> file_paths = utils::Split(files_str, ',');
  if (file_paths.empty()) {
    output::PrintError("请至少提供一个文件路径");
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
  if (!EnsureInstanceRunning(*instance, "导出文件")) {
    return cli_support::kInvalidStateErrorCode;
  }

  int submitted = 0;
  for (const std::string& path : file_paths) {
    const std::string trimmed = utils::Trim(path);
    if (trimmed.empty()) {
      continue;
    }
    const bridge::OpResult result =
        runtime.bridge.ExportFileFromInstance(instance->instance_code, ToQ(trimmed));
    if (!result.ok) {
      output::PrintError(ToStd(result.error) + " (" + trimmed + ")");
      return cli_support::kGeneralErrorCode;
    }
    ++submitted;
  }

  output::PrintSuccess("已提交 " + std::to_string(submitted) + " 个文件的导出申请，等待审核。");
  output::PrintInfo("导出申请审核通过后永久有效。");
  output::PrintInfo("审核通过后，dvagentd 会把文件复制到本机导出目录；用 dv instance show " +
                    ToStd(instance->instance_code) + " --section exports 查看「导出位置」。");
  return 0;
}

void ExportFileCommand::PrintHelp() const {
  std::cout << "提交文件导出申请 (dv instance export)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance export <实例编号> -f <文件路径>[,<文件路径>...] "
               "[--reason <原因>]"
            << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -f, --files <路径>  要导出的文件路径，逗号分隔 (必填)" << std::endl;
  std::cout << "  --reason <原因>     申请原因 (最多500字符)" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 文件必须位于实例挂载目录内；需实例处于运行中。" << std::endl;
  std::cout << "      导出申请没有时限，审核通过后永久有效。" << std::endl;
  std::cout << "      实例里的文件受内核保护，不能直接 cp/mv 出来：审核通过后由 dvagentd"
            << std::endl;
  std::cout << "      复制到本机导出目录，位置见 dv instance show <实例编号> --section exports"
            << std::endl;
  std::cout << "      的「导出位置」列。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeExportFileCommand() {
  return std::make_unique<ExportFileCommand>();
}

}  // namespace instance_commands
