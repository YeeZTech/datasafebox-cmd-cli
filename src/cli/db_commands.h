#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_DB_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_DB_COMMANDS_H_

#include <string>

#include "command_parser.h"

// 隐藏的数据库调试命令组 (dv db)。本地域数据库 (domain.db) 由 WCDB 加密，
// 普通 sqlite 工具无法直接读取；这里经 dvagentd 复用其已解密的活动句柄 dump
// 原始表，供排障。该命令组刻意不在 `dv --help` 中列出。
namespace db_commands {
int Execute(const std::string& action, const CommandOptions& options);
void PrintHelp();
void PrintActionHelp(const std::string& action);
}  // namespace db_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_DB_COMMANDS_H_
