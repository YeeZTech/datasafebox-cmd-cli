#include "command_parser.h"

#include <iostream>
#include <string>

#include "audit_commands.h"
#include "auth_commands.h"
#include "bridge/jwt_claims.h"
#include "bridge/session_store.h"
#include "command_support.h"
#include "config/cli_config.h"
#include "config_commands.h"
#include "db_commands.h"
#include "domain_commands.h"
#include "events_commands.h"
#include "instance_commands.h"
#include "message_commands.h"
#include "transfer_commands.h"
#include "utils/table_printer.h"

#ifndef DV_VERSION
#define DV_VERSION "unknown"
#endif

namespace {

const cli_support::CommandGroup kCommandGroups[] = {
    {"auth", auth_commands::Execute},
    {"domain", domain_commands::Execute},
    {"instance", instance_commands::Execute},
    {"transfer", transfer_commands::Execute},
    {"audit", audit_commands::Execute},
    {"message", message_commands::Execute},
    // 隐藏命令组：仍可调度，但刻意不在 PrintHelp() 中展示（--env 全局选项同样隐藏）。
    {"config", config_commands::Execute},
    {"events", events_commands::Execute},
    // 隐藏的维护命令组：可调度，但刻意不在 PrintHelp() 的子命令组列表中展示。
    {"db", db_commands::Execute},
};

bool IsOptionToken(const std::string& arg) { return !arg.empty() && arg[0] == '-'; }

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
  if (arg == "--env" && *arg_index + 1 < args.size()) {
    options->env = args[*arg_index + 1];
    options->options["env"] = options->env;
    *arg_index += 2;
    return true;
  }
  if (arg.rfind("--env=", 0) == 0) {
    options->env = arg.substr(std::string("--env=").size());
    options->options["env"] = options->env;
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

    // 一切在 "--" 之后的都是别的程序的命令行，原样收下：`dv instance
    // add-whitelist I1 -- /usr/bin/python3 infer.py --batch 8` 里的 --batch
    // 属于 python，不是 dv 的选项。
    if (arg == "--") {
      for (size_t rest = arg_index + 1; rest < args_.size(); ++rest) {
        options_.trailing_args.push_back(args_[rest]);
      }
      break;
    }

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
        // Preserve selector presence without inventing a value.
        options_.options[key] = (key == "disk" || key == "path") ? "" : "true";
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

  // 应用本次调用的环境覆盖（每次都先清除，保证按本次 --env 重新生效）。
  // 必须在任何 AppContext / 数据目录解析之前完成。
  cli_config::SetEnvOverride(QString());
  if (!options_.env.empty()) {
    const QString env = QString::fromStdString(options_.env);
    if (!cli_config::IsValidEnvId(env)) {
      output::PrintError("无效的环境: " + options_.env + "（可选 test 或 prod）");
      return cli_support::kUnknownActionErrorCode;
    }
    cli_config::SetEnvOverride(env);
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

  if (command_group_ == "auth" || command_group_ == "instance") {
    return true;
  }

  if (command_group_ == "domain") {
    if (action_ == "create" || action_ == "close" || action_ == "delete" || action_ == "add-user" ||
        action_ == "remove-user" || action_ == "encrypt") {
      return false;
    }
    return true;
  }

  if (command_group_ == "audit") {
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

  return true;
}

int CommandParser::EnsureCommandAllowedByArrears() const {
  if (ShouldBypassArrearsCheck()) {
    return 0;
  }

  const auto session = bridge::session_store::Load();
  if (!session.has_value()) {
    output::PrintError("当前登录态无效，请重新登录。");
    return cli_support::kLoginRequiredErrorCode;
  }
  // token 已过期时后端会拒绝欠费查询，报出的"欠费检查失败"会掩盖真实原因，
  // 这里先本地判定并按统一文案提示重新登录。
  if (bridge::IsJwtExpired(session->access_token)) {
    output::PrintError(bridge::kSessionExpiredMessage);
    return cli_support::kLoginRequiredErrorCode;
  }

  const auto ctx = cli_support::AppContext::Default();
  if (!ctx.backend.Enabled()) {
    return 0;
  }

  const auto arrears = ctx.backend.CheckArrears(session->access_token);
  if (arrears.ok) {
    return 0;
  }
  if (arrears.blocked) {
    output::PrintError(arrears.message.isEmpty() ? "账号欠费停服，操作受限"
                                                 : cli_support::ToStd(arrears.message));
    return cli_support::kGeneralErrorCode;
  }
  output::PrintError(arrears.error.isEmpty()
                         ? "欠费检查失败: 调用 /api/user/arrears/overview 失败"
                         : ("欠费检查失败: " + cli_support::ToStd(arrears.error)));
  return cli_support::kGeneralErrorCode;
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
  std::cout << "  transfer  加密文件传输 (凭取件码从控制台取回)" << std::endl;
  std::cout << "  audit     审核相关" << std::endl;
  std::cout << "  message   消息中心" << std::endl;
  std::cout << "  events    实时内核拦截事件流" << std::endl;
  std::cout << std::endl;
  std::cout << "全局选项:" << std::endl;
  std::cout << "  -h, --help      显示帮助信息" << std::endl;
  std::cout << "  -v, --version   显示版本信息" << std::endl;
  std::cout << "  --format <格式> 输出格式: table (默认), json" << std::endl;
  std::cout << std::endl;
  std::cout << "使用 'dv <子命令组> --help' 查看子命令详情" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv auth login" << std::endl;
  std::cout << "  dv domain list" << std::endl;
  std::cout << "  dv audit list" << std::endl;
  std::cout << "  dv message list" << std::endl;
}

void CommandParser::PrintVersion() const { std::cout << "dv version " << DV_VERSION << std::endl; }
