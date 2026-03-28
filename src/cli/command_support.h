#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_SUPPORT_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_SUPPORT_H_

#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "command_parser.h"
#include "db/database.h"
#include "net/api_client.h"
#include "utils/table_printer.h"

namespace cli_support {

constexpr int kDatabaseErrorCode = 1;
constexpr int kUnknownActionErrorCode = 2;
constexpr int kLoginRequiredErrorCode = 3;

struct RuntimeRequirements {
  RuntimeRequirements(bool require_login = true, bool require_token = false,
                      std::string missing_token_error = "未找到当前登录用户的 token")
      : require_login(require_login),
        require_token(require_token),
        missing_token_error(std::move(missing_token_error)) {}

  bool require_login;
  bool require_token;
  std::string missing_token_error;
};

struct CommandRuntime {
  CommandRuntime();

  Database& db;
  api_client::Client& api;
  std::string current_user;
  std::unique_ptr<User> current_user_info;
  std::string token;
};

int PrepareRuntime(CommandRuntime* runtime,
                   const RuntimeRequirements& requirements = RuntimeRequirements());
int RequireLoggedIn();
bool IsLoggedIn();
std::string GetCurrentUser();

bool IsNullLiteral(const std::string& value);
bool HasMeaningfulText(const std::string& value);
std::string DisplayNullableText(const std::string& value);
std::string ChooseCreator(const std::string& auth_user_id, const std::string& fallback);
std::string ChooseApplicant(const std::string& auth_user_id, const std::string& fallback);
std::string ResolveDisplayName(Database& db, const std::string& auth_user_id);
std::string InstanceStatusFromBackend(int status);
std::string AggregateWhitelistApplyStatus(int aggregated_status);
bool PrintAccountArrearsBlock(const api_client::Client::BackendResultMeta& backend_result);

template <typename BackendItem>
int AggregateWhitelistApplyState(const std::vector<BackendItem>& items) {
  int aggregated_status = -1;
  for (const auto& item : items) {
    if (aggregated_status < 0) {
      aggregated_status = item.is_approved;
    } else if (aggregated_status == 0 || item.is_approved == 0) {
      aggregated_status = 0;
    } else if (aggregated_status == 2 || item.is_approved == 2) {
      aggregated_status = 2;
    } else {
      aggregated_status = 1;
    }
  }
  return aggregated_status;
}

struct CommandAction {
  const char* name;
  const char* summary;
  int (*handler)(const CommandOptions&);
  void (*help_printer)();
};

template <std::size_t N>
const CommandAction* FindAction(const std::string& action, const CommandAction (&actions)[N]) {
  for (const auto& candidate : actions) {
    if (action == candidate.name) {
      return &candidate;
    }
  }
  return nullptr;
}

template <std::size_t N, typename PrintHelpFn>
int DispatchAction(const std::string& action, const CommandOptions& options,
                   const CommandAction (&actions)[N], PrintHelpFn&& print_help) {
  const CommandAction* match = FindAction(action, actions);
  if (!match) {
    output::PrintError("未知操作: " + action);
    print_help();
    return kUnknownActionErrorCode;
  }
  return match->handler(options);
}

template <std::size_t N, typename PrintHelpFn>
void PrintActionHelp(const std::string& action, const CommandAction (&actions)[N],
                     PrintHelpFn&& print_help) {
  const CommandAction* match = FindAction(action, actions);
  if (!match || !match->help_printer) {
    print_help();
    return;
  }
  match->help_printer();
}

template <std::size_t N>
void PrintActionList(const CommandAction (&actions)[N]) {
  std::size_t width = 0;
  for (const auto& action : actions) {
    width = std::max(width, std::char_traits<char>::length(action.name));
  }

  for (const auto& action : actions) {
    std::cout << "  " << std::left << std::setw(static_cast<int>(width)) << action.name << " "
              << action.summary << std::endl;
  }
}

struct CommandGroup {
  const char* name;
  int (*handler)(const std::string&, const CommandOptions&);
};

template <std::size_t N, typename PrintHelpFn>
int DispatchCommandGroup(const std::string& command_group, const std::string& action,
                         const CommandOptions& options, const CommandGroup (&groups)[N],
                         PrintHelpFn&& print_help) {
  for (const auto& group : groups) {
    if (command_group == group.name) {
      return group.handler(action, options);
    }
  }

  output::PrintError("未知命令组: " + command_group);
  print_help();
  return kDatabaseErrorCode;
}

}  // namespace cli_support

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_SUPPORT_H_
