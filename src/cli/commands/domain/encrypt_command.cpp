#include <QDir>
#include <QFileInfo>
#include <iostream>
#include <memory>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace domain_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

// 目标路径规则与桌面端一致：默认 <源文件名>.sealed 放到输出目录（缺省为源文件
// 所在目录），重名时追加 " (N)"。
QString ResolveTargetFilePath(const QString& source_file, const QString& output_option) {
  const QFileInfo source_info(source_file.trimmed());
  const QString source_name = source_info.fileName().trimmed();
  if (source_name.isEmpty()) {
    return QString();
  }

  const QString trimmed_output = output_option.trimmed();
  if (!trimmed_output.isEmpty() && !QFileInfo(trimmed_output).isDir()) {
    // 显式给定目标文件路径。
    return QDir::cleanPath(trimmed_output);
  }

  const QString target_dir_path =
      trimmed_output.isEmpty() ? source_info.absolutePath() : trimmed_output;
  QDir target_dir(target_dir_path);
  QString candidate = QDir::cleanPath(target_dir.filePath(source_name + QStringLiteral(".sealed")));
  if (!QFileInfo::exists(candidate)) {
    return candidate;
  }
  for (int i = 1; i < 10000; ++i) {
    candidate =
        QDir::cleanPath(target_dir.filePath(source_name + QStringLiteral(" (%1).sealed").arg(i)));
    if (!QFileInfo::exists(candidate)) {
      return candidate;
    }
  }
  return QString();
}

class EncryptCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "encrypt"; }
  const char* Summary() const override { return "加密文件至安全域"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int EncryptCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string file_path = options.GetOption("f", options.GetOption("file"));
  const std::string output_path = options.GetOption("o", options.GetOption("output", ""));

  if (identifier.empty()) {
    output::PrintError("请提供目标安全域编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (file_path.empty()) {
    output::PrintError("请提供要加密的文件路径 (-f 或 --file)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (!QFileInfo(ToQ(file_path)).isFile()) {
    output::PrintError("文件不存在: " + file_path);
    return cli_support::kNotFoundErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto detail = cli_support::ResolveDomain(runtime, identifier, rc);
  if (!detail.has_value()) {
    return rc;
  }
  if (!EnsureDomainWritable(*detail, "加密文件")) {
    return cli_support::kInvalidStateErrorCode;
  }
  if (detail->domain_pub_key.trimmed().isEmpty()) {
    output::PrintError("安全域 \"" + ToStd(detail->domain_name) + "\" 缺少公钥，无法加密文件");
    return cli_support::kInvalidStateErrorCode;
  }

  const QString source_file = QFileInfo(ToQ(file_path)).absoluteFilePath();
  const QString trimmed_output = ToQ(output_path).trimmed();
  if (!trimmed_output.isEmpty() && !QFileInfo(trimmed_output).isDir() &&
      (QFileInfo::exists(trimmed_output) || QFileInfo(trimmed_output).isSymLink())) {
    output::PrintError("目标文件已存在，拒绝覆盖: " + output_path);
    return cli_support::kInvalidStateErrorCode;
  }
  const QString target_file = ResolveTargetFilePath(source_file, trimmed_output);
  if (target_file.isEmpty()) {
    output::PrintError("无法确定加密输出路径");
    return cli_support::kGeneralErrorCode;
  }

  std::cout << "正在加密..." << std::endl;
  const bridge::OpResult result = runtime.bridge.EncryptFile(
      source_file, target_file, detail->domain_pub_key, detail->domain_code,
      [](quint64 processed, quint64 total) {
        if (total > 0) {
          PrintEncryptProgressLine(static_cast<int>(processed * 100 / total));
        }
      });
  std::cout << std::endl;

  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("加密成功！");
  std::vector<std::pair<std::string, std::string>> items = {{"安全域", ToStd(detail->domain_name)},
                                                            {"源文件", ToStd(source_file)},
                                                            {"输出文件", ToStd(target_file)}};
  output::PrintDetailBox("加密结果", items);
  return 0;
}

void EncryptCommand::PrintHelp() const {
  std::cout << "加密文件至安全域 (dv domain encrypt)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain encrypt <安全域编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -f, --file <路径>    要加密的文件 (必填)" << std::endl;
  std::cout << "  -o, --output <路径>  输出文件或目录 (默认: 源文件目录)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain encrypt DOM_xxx -f /path/to/file.docx" << std::endl;
  std::cout << "  dv domain encrypt DOM_xxx -f data.xlsx -o /tmp/out" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeEncryptCommand() {
  return std::make_unique<EncryptCommand>();
}

}  // namespace domain_commands
