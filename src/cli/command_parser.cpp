#include "command_parser.h"

#include <iostream>
#include <string>

#include <openssl/crypto.h>
#include <openssl/sha.h>

#include "audit_commands.h"
#include "auth_commands.h"
#include "command_support.h"
#include "db/database.h"
#include "db_commands.h"
#include "domain_commands.h"
#include "instance_commands.h"
#include "kernel/trammel_client.h"
#include "message_commands.h"
#include "net/api_client.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

#ifndef DV_VERSION
#define DV_VERSION "unknown"
#endif

namespace {

std::string ArrearsCheckErrorMessage(const api_client::Client::BackendResultMeta& backend_result,
                                     const std::string& error) {
  if (!backend_result.result_desc.empty()) {
    return backend_result.result_desc;
  }
  if (!error.empty()) {
    return "欠费检查失败: " + error;
  }
  return "欠费检查失败: 调用 /api/user/arrears/overview 失败";
}

const cli_support::CommandGroup kCommandGroups[] = {
    {"auth", auth_commands::Execute},         {"domain", domain_commands::Execute},
    {"instance", instance_commands::Execute}, {"audit", audit_commands::Execute},
    {"message", message_commands::Execute},   {"db", db_commands::Execute},
};

bool IsOptionToken(const std::string& arg) { return !arg.empty() && arg[0] == '-'; }

bool VerifyMaintenanceToken() {
  static const char kExpectedHex[] = MAINTENANCE_TOKEN_HASH;
  if (kExpectedHex[0] == '\0' || sizeof(kExpectedHex) - 1 != SHA256_DIGEST_LENGTH * 2) {
    return false;
  }

  unsigned char expected[SHA256_DIGEST_LENGTH];
  for (size_t i = 0; i < SHA256_DIGEST_LENGTH; ++i) {
    unsigned char byte = 0;
    if (!utils::TryParseHexByte(std::string(kExpectedHex + i * 2, 2), &byte)) {
      return false;
    }
    expected[i] = byte;
  }

  std::string password = utils::ReadPassword("输入密码: ");
  if (password.empty()) {
    return false;
  }

  unsigned char digest[SHA256_DIGEST_LENGTH];
  SHA256_CTX ctx;
  SHA256_Init(&ctx);
  SHA256_Update(&ctx, password.data(), password.size());
  SHA256_Final(digest, &ctx);
  OPENSSL_cleanse(&password[0], password.size());

  int diff = CRYPTO_memcmp(digest, expected, SHA256_DIGEST_LENGTH);
  OPENSSL_cleanse(digest, sizeof(digest));
  OPENSSL_cleanse(expected, sizeof(expected));
  return diff == 0;
}

bool ParseGlobalOption(const std::vector<std::string>& args, size_t* arg_index,
                       CommandOptions* options) {
  if (!arg_index || !options || *arg_index >= args.size()) {
    return false;
  }

  const std::string& arg = args[*arg_index];
  if (arg == "-h" || arg == "--help") {
    options->help = true;
    ++(*arg_index);
    return true;
  }
  if (arg == "-v" || arg == "--version") {
    options->version = true;
    ++(*arg_index);
    return true;
  }
  if (arg == "--no-color") {
    options->no_color = true;
    ++(*arg_index);
    return true;
  }
  if (arg == "-q" || arg == "--quiet") {
    options->quiet = true;
    ++(*arg_index);
    return true;
  }
  if (arg == "--debug") {
    options->debug = true;
    ++(*arg_index);
    return true;
  }
  if (arg == "--force") {
    options->force = true;
    ++(*arg_index);
    return true;
  }
  if (arg == "--format" && *arg_index + 1 < args.size()) {
    options->format = args[*arg_index + 1];
    options->options["format"] = options->format;
    *arg_index += 2;
    return true;
  }
  if (arg.rfind("--format=", 0) == 0) {
    options->format = arg.substr(std::string("--format=").size());
    options->options["format"] = options->format;
    ++(*arg_index);
    return true;
  }

  return false;
}

}  // namespace

CommandParser::CommandParser(int argc, char* argv[]) { ParseArgs(argc, argv); }

void CommandParser::ParseArgs(int argc, char* argv[]) {
  // Store all arguments
  for (int i = 1; i < argc; ++i) {
    args_.push_back(argv[i]);
  }

  // Parse command group and action
  size_t arg_index = 0;

  // Check for global options first
  while (arg_index < args_.size()) {
    const std::string& arg = args_[arg_index];

    if (ParseGlobalOption(args_, &arg_index, &options_)) {
      continue;
    } else if (!IsOptionToken(arg)) {
      break;  // Not an option, must be command group
    } else {
      ++arg_index;  // Skip unknown option at this level
    }
  }

  // Get command group
  if (arg_index < args_.size() && !IsOptionToken(args_[arg_index])) {
    command_group_ = args_[arg_index++];
  }

  // Get action
  if (arg_index < args_.size() && !IsOptionToken(args_[arg_index])) {
    action_ = args_[arg_index++];
  }

  // Parse remaining arguments as options or positional args
  while (arg_index < args_.size()) {
    const std::string& arg = args_[arg_index];

    if (ParseGlobalOption(args_, &arg_index, &options_)) {
      continue;
    } else if (arg.length() >= 2 && arg[0] == '-' && arg[1] == '-') {
      // Long option
      std::string key = arg.substr(2);
      size_t eq_pos = key.find('=');
      if (eq_pos != std::string::npos) {
        options_.options[key.substr(0, eq_pos)] = key.substr(eq_pos + 1);
      } else if (arg_index + 1 < args_.size() && !IsOptionToken(args_[arg_index + 1])) {
        options_.options[key] = args_[++arg_index];
      } else {
        options_.options[key] = "true";
      }
    } else if (arg.length() >= 2 && arg[0] == '-') {
      // Short option
      char key = arg[1];
      std::string key_str(1, key);
      if (arg.length() > 2) {
        options_.options[key_str] = arg.substr(2);
      } else if (arg_index + 1 < args_.size() && !IsOptionToken(args_[arg_index + 1])) {
        options_.options[key_str] = args_[++arg_index];
      } else {
        options_.options[key_str] = "true";
      }
    } else {
      // Positional argument
      options_.positional_args.push_back(arg);
    }
    ++arg_index;
  }
}

int CommandParser::Execute() {
  if (options_.version) {
    PrintVersion();
    return 0;
  }

  if (!options_.help && command_group_ == "__sys" && action_ == "release") {
    if (!VerifyMaintenanceToken()) {
      output::PrintError("密码校验失败");
      return 1;
    }
    std::string error;
    if (!kernel::GetTrammelClient().Unpin(error)) {
      output::PrintError(error.empty() ? "操作失败" : error);
      return 1;
    }
    return 0;
  }

  if (command_group_.empty()) {
    PrintHelp();
    return 0;
  }

  int arrears_check_result = EnsureCommandAllowedByArrears();
  if (arrears_check_result != 0) {
    return arrears_check_result;
  }

  return cli_support::DispatchCommandGroup(command_group_, action_, options_, kCommandGroups,
                                           [this]() { PrintHelp(); });
}

bool CommandParser::ShouldBypassArrearsCheck() const {
  if (options_.help || options_.version || command_group_.empty() || action_.empty()) {
    return true;
  }

  if (command_group_ == "auth") {
    return true;
  }

  if (command_group_ == "domain") {
    if (action_ == "list" || action_ == "show") {
      return true;
    }
    if (action_ == "create" || action_ == "close" || action_ == "add-user" ||
        action_ == "remove-user" || action_ == "encrypt") {
      return false;
    }
    return true;
  }

  if (command_group_ == "instance") {
    if (action_ == "list") {
      return true;
    }
    if (action_ == "show") {
      return options_.GetOption("section", "all") == "info";
    }
    if (action_ == "create" || action_ == "start" || action_ == "delete" ||
        action_ == "add-whitelist" || action_ == "remove-whitelist" || action_ == "import" ||
        action_ == "export") {
      return false;
    }
    return true;
  }

  if (command_group_ == "audit") {
    if (action_ == "list" || action_ == "instance-detail" || action_ == "whitelist-detail" ||
        action_ == "export-detail") {
      return true;
    }
    if (action_ == "instance" || action_ == "whitelist" || action_ == "export") {
      return false;
    }
    return true;
  }

  if (command_group_ == "message") {
    if (action_ == "list" || action_ == "show" || action_ == "read" || action_ == "read-all" ||
        action_ == "delete") {
      return false;
    }
    return true;
  }

  if (command_group_ == "db") {
    if (action_ == "show" || action_ == "list-tables") {
      return true;
    }
    return true;
  }

  return true;
}

int CommandParser::EnsureCommandAllowedByArrears() const {
  if (ShouldBypassArrearsCheck()) {
    return 0;
  }

  cli_support::CommandRuntime runtime(cli_support::AppContext::Default());
  int runtime_rc = cli_support::PrepareRuntime(
      &runtime, cli_support::RuntimeRequirements(true, true, "当前登录态无效，请重新登录。"));
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  api_client::Client::BackendResultMeta backend_result;
  std::string error;
  if (!runtime.api.CheckCurrentAccountArrears(runtime.token, &backend_result, &error)) {
    if (cli_support::PrintAccountArrearsBlock(backend_result)) {
      return 1;
    }

    output::PrintError(ArrearsCheckErrorMessage(backend_result, error));
    return 1;
  }

  return 0;
}

void CommandParser::PrintHelp() const {
  std::cout << "数据安全柜命令行工具 (dv) v" << DV_VERSION << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv <子命令组> <操作> [参数] [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "子命令组:" << std::endl;
  std::cout << "  auth      用户认证相关" << std::endl;
  std::cout << "  domain    安全域管理" << std::endl;
  std::cout << "  instance  安全域实例管理" << std::endl;
  std::cout << "  audit     审核相关" << std::endl;
  std::cout << "  message   消息中心" << std::endl;
  std::cout << std::endl;
  std::cout << "全局选项:" << std::endl;
  std::cout << "  -h, --help      显示帮助信息" << std::endl;
  std::cout << "  -v, --version   显示版本信息" << std::endl;
  std::cout << "  --format <格式> 输出格式: table (默认), json" << std::endl;
  std::cout << "  --no-color      禁用彩色输出" << std::endl;
  std::cout << "  -q, --quiet     静默模式" << std::endl;
  std::cout << "  --debug         调试模式" << std::endl;
  std::cout << std::endl;
  std::cout << "使用 'dv <子命令组> --help' 查看子命令详情" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv auth login" << std::endl;
  std::cout << "  dv domain list" << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" "
               "--disk /data/safebox"
            << std::endl;
  std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" "
               "--disk /data/safebox --whitelist /usr/bin/ls"
            << std::endl;
}

void CommandParser::PrintVersion() const { std::cout << "dv version " << DV_VERSION << std::endl; }
