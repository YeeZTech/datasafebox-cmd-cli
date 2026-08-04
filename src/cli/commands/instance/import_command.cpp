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

class ImportFileCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "import"; }
  const char* Summary() const override { return "导入文件到实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ImportFileCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string file_path = options.GetOption("f", options.GetOption("file"));

  if (identifier.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (file_path.empty()) {
    output::PrintError("请提供要导入的文件路径 (-f 或 --file)");
    return cli_support::kUnknownActionErrorCode;
  }

  // The import runs inside dvagentd, whose working directory is "/" (a systemd
  // daemon), not the user's shell cwd. Resolve the path to an absolute one here
  // — while we still have the caller's cwd — so a relative "-f file.sealed"
  // does not turn into "/file.sealed" and fail as "invalid file" in dvagentd.
  const std::string absolute_file_path = utils::CanonicalizePath(file_path);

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
  if (!EnsureInstanceRunning(*instance, "导入文件")) {
    return cli_support::kInvalidStateErrorCode;
  }

  std::cout << std::endl;
  const bool sealed = absolute_file_path.size() >= 7 &&
                      absolute_file_path.compare(absolute_file_path.size() - 7, 7, ".sealed") == 0;
  std::cout << (sealed ? "正在解密并导入文件..." : "正在导入文件...") << std::endl;

  int last_percent = -1;
  const bridge::OpResult result = runtime.bridge.ImportFileToInstance(
      instance->instance_code, ToQ(absolute_file_path),
      [&last_percent](quint64 processed, quint64 total) {
        if (total == 0) {
          return;
        }
        const int percent = static_cast<int>((processed * 100) / total);
        if (percent != last_percent) {
          last_percent = percent;
          std::cout << "\r进度: " << percent << "%" << std::flush;
        }
      });
  if (last_percent >= 0) {
    std::cout << std::endl;
  }
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("文件已导入实例 \"" + ToStd(instance->instance_name) + "\"。");
  return 0;
}

void ImportFileCommand::PrintHelp() const {
  std::cout << "导入文件到实例 (dv instance import)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance import <实例编号> -f <文件路径>" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -f, --file <路径>  要导入的文件路径 (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: .sealed 文件会用安全域私钥自动解密后写入实例挂载目录；"
               "其余文件直接复制。需实例处于运行中。"
            << std::endl;
  std::cout << "      若文件还在数据安全柜控制台那台机器上，无需手工拷贝，"
               "可用 dv transfer recv <取件码> --import <实例编号> 一步取回并导入。"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeImportFileCommand() {
  return std::make_unique<ImportFileCommand>();
}

}  // namespace instance_commands
