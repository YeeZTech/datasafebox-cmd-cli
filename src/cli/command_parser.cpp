#include "command_parser.h"

#include <iostream>

#include "audit_commands.h"
#include "auth_commands.h"
#include "db/database.h"
#include "db_commands.h"
#include "domain_commands.h"
#include "instance_commands.h"
#include "message_commands.h"
#include "net/api_client.h"
#include "utils/table_printer.h"

#ifndef DV_VERSION
#define DV_VERSION "unknown"
#endif

namespace {

std::string AccountArrearsBlockMessage(
    const api_client::Client::BackendResultMeta& backend_result) {
  return backend_result.result_desc.empty() ? "账号欠费停服，操作受限" : backend_result.result_desc;
}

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

    if (arg == "-h" || arg == "--help") {
      options_.help = true;
      ++arg_index;
    } else if (arg == "-v" || arg == "--version") {
      options_.version = true;
      ++arg_index;
    } else if (arg == "--no-color") {
      options_.no_color = true;
      ++arg_index;
    } else if (arg == "-q" || arg == "--quiet") {
      options_.quiet = true;
      ++arg_index;
    } else if (arg == "--debug") {
      options_.debug = true;
      ++arg_index;
    } else if (arg == "--force") {
      options_.force = true;
      ++arg_index;
    } else if (arg == "--format" && arg_index + 1 < args_.size()) {
      options_.format = args_[++arg_index];
      ++arg_index;
    } else if (arg[0] != '-') {
      break;  // Not an option, must be command group
    } else {
      ++arg_index;  // Skip unknown option at this level
    }
  }

  // Get command group
  if (arg_index < args_.size() && args_[arg_index][0] != '-') {
    command_group_ = args_[arg_index++];
  }

  // Get action
  if (arg_index < args_.size() && args_[arg_index][0] != '-') {
    action_ = args_[arg_index++];
  }

  // Parse remaining arguments as options or positional args
  while (arg_index < args_.size()) {
    const std::string& arg = args_[arg_index];

    if (arg == "-h" || arg == "--help") {
      options_.help = true;
    } else if (arg == "-v" || arg == "--version") {
      options_.version = true;
    } else if (arg == "--force") {
      options_.force = true;
    } else if (arg == "--format" && arg_index + 1 < args_.size()) {
      options_.format = args_[++arg_index];
      options_.options["format"] = options_.format;
    } else if (arg.rfind("--format=", 0) == 0) {
      options_.format = arg.substr(std::string("--format=").size());
      options_.options["format"] = options_.format;
    } else if (arg.length() >= 2 && arg[0] == '-' && arg[1] == '-') {
      // Long option
      std::string key = arg.substr(2);
      size_t eq_pos = key.find('=');
      if (eq_pos != std::string::npos) {
        options_.options[key.substr(0, eq_pos)] = key.substr(eq_pos + 1);
      } else if (arg_index + 1 < args_.size() && args_[arg_index + 1][0] != '-') {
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
      } else if (arg_index + 1 < args_.size() && args_[arg_index + 1][0] != '-') {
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

  if (command_group_.empty()) {
    PrintHelp();
    return 0;
  }

  int arrears_check_result = EnsureCommandAllowedByArrears();
  if (arrears_check_result != 0) {
    return arrears_check_result;
  }

  if (command_group_ == "auth") {
    return auth_commands::Execute(action_, options_);
  } else if (command_group_ == "domain") {
    return domain_commands::Execute(action_, options_);
  } else if (command_group_ == "instance") {
    return instance_commands::Execute(action_, options_);
  } else if (command_group_ == "audit") {
    return audit_commands::Execute(action_, options_);
  } else if (command_group_ == "message") {
    return message_commands::Execute(action_, options_);
  } else if (command_group_ == "db") {
    return db_commands::Execute(action_, options_);
  } else {
    output::PrintError("未知命令组: " + command_group_);
    PrintHelp();
    return 1;
  }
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
    if (action_ == "list" || action_ == "show") {
      return true;
    }
    if (action_ == "create" || action_ == "start" || action_ == "delete" ||
        action_ == "add-whitelist" || action_ == "remove-whitelist" || action_ == "import" ||
        action_ == "export" || action_ == "submit") {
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

  if (!auth_commands::IsLoggedIn()) {
    output::PrintError("请先登录。使用 'dv auth login' 登录。");
    return 3;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }
  std::string current_user = auth_commands::GetCurrentUser();
  if (current_user.empty()) {
    output::PrintError("请先登录。使用 'dv auth login' 登录。");
    return 3;
  }

  auto current_user_info = db.GetUserByAuthUserId(current_user);
  if (!current_user_info || current_user_info->token.empty()) {
    output::PrintError("当前登录态无效，请重新登录。");
    return 3;
  }

  api_client::Client::BackendResultMeta backend_result;
  std::string error;
  auto& api = api_client::Client::Instance();
  if (!api.CheckCurrentAccountArrears(current_user_info->token, &backend_result, &error)) {
    if (backend_result.IsAccountArrearsBlock()) {
      output::PrintError(AccountArrearsBlockMessage(backend_result));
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
