#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_COMMON_H_

#include <string>

#include "cli/command_support.h"

// Helpers shared by the domain command implementations. Internal to this command group.
namespace domain_commands {

// 已关闭/创建失败的安全域不可执行写操作；不满足时打印错误。
bool EnsureDomainWritable(const dscc::DomainInfo& info, const std::string& action_text);

// 仅安全域创建者可执行的操作校验；不满足时打印错误。
bool EnsureCreator(const cli_support::CommandRuntime& runtime, const dscc::DomainInfo& info,
                   const std::string& action_text);

// 把账号/用户名输入解析为可见用户（经 casdoor /api/get-user）。失败时填充 error。
bool ResolveVisibleUserInput(const cli_support::CommandRuntime& runtime, const std::string& input,
                             dscc::VisibleUserInfo* user, std::string* error);

// 终端加密进度条。
void PrintEncryptProgressLine(int percent);

}  // namespace domain_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_DOMAIN_COMMON_H_
