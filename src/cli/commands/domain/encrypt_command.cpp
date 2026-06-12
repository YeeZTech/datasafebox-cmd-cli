#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "cli/domain_commands.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::ChooseCreator;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::PayerFromPayType;

namespace domain_commands {
namespace {

class EncryptCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "encrypt"; }
  const char* Summary() const override { return "加密文件至安全域"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int EncryptCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string file_path = options.GetOption("f", options.GetOption("file"));
  std::string output_path = options.GetOption("o", options.GetOption("output", ""));

  if (identifier.empty()) {
    output::PrintError("请提供目标安全域名称、安全域编号或公钥");
    return 2;
  }
  if (file_path.empty()) {
    output::PrintError("请提供要加密的文件路径 (-f 或 --file)");
    return 2;
  }

  if (!utils::FileExists(file_path)) {
    output::PrintError("文件不存在: " + file_path);
    return 9;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  if (detail->status == "已关闭") {
    output::PrintError("安全域 \"" + detail->name +
                       "\" 已关闭，处于只读状态，无法加密文件至安全域");
    return 7;
  }
  if (detail->status != "运行中") {
    output::PrintError("安全域 \"" + detail->name + "\" 不在运行状态，无法加密文件");
    return 7;
  }

  // Generate unique output path
  if (output_path.empty()) {
    output_path = encrypt_utils::GenerateSealedPath(file_path, "");
  } else {
    output_path = encrypt_utils::EnsureUniquePath(output_path);
  }

  // Perform real encryption using encrypt_utils
  std::cout << std::endl;
  std::cout << "正在加密文件..." << std::endl;

  uintmax_t input_bytes = SafeFileSize(file_path);
  std::atomic<bool> encrypt_done(false);
  std::atomic<int> encrypt_result(1);

  std::thread worker([&encrypt_done, &encrypt_result, &file_path, &detail, output_path]() {
    encrypt_result.store(encrypt_utils::EncryptFile(file_path, output_path, detail->public_key));
    encrypt_done.store(true);
  });

  int last_percent = 0;
  while (!encrypt_done.load()) {
    uintmax_t output_bytes = SafeFileSize(output_path);
    if (output_bytes > 0 || input_bytes == 0) {
      int percent = CalculateEncryptPercent(output_bytes, input_bytes);
      if (percent != last_percent) {
        PrintEncryptProgressLine(percent);
        last_percent = percent;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  worker.join();
  int result = encrypt_result.load();

  if (result != 0) {
    std::cout << std::endl;
    output::PrintError("文件加密失败，错误码: " + std::to_string(result));
    return 1;
  }

  PrintEncryptProgressLine(100);
  std::cout << std::endl;
  std::cout << std::endl;

  output::PrintSuccess("加密成功！");
  std::cout << "原文件: " << file_path << std::endl;
  std::cout << "加密文件: " << output_path << std::endl;
  std::cout << "目标安全域: " << detail->name << std::endl;

  return 0;
}

void EncryptCommand::PrintHelp() const {
  std::cout << "加密文件至安全域 (dv domain encrypt)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain encrypt <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -f, --file <文件路径>    要加密的文件路径 (必填)" << std::endl;
  std::cout << "  -o, --output <输出路径>  加密后文件的输出路径 (默认: 原文件名.sealed)"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain encrypt \"研发数据域\" -f /path/to/file.docx" << std::endl;
  std::cout << "  dv domain encrypt \"研发数据域\" -f data.xlsx -o data_encrypted.sealed"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeEncryptCommand() {
  return std::make_unique<EncryptCommand>();
}

int Encrypt(const CommandOptions& options) {
  return EncryptCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
