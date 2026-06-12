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

#include "app_context.h"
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
  explicit CommandRuntime(const AppContext& ctx);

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

std::string ResolveDisplayName(Database& db, const std::string& auth_user_id);
bool PrintAccountArrearsBlock(const api_client::Client::BackendResultMeta& backend_result);

// Looks up a domain by code or name; prints the error and sets rc on failure.
std::unique_ptr<Domain> ResolveDomain(Database& db, const std::string& identifier, int& rc);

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
