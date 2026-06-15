#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_

#include <string>

#include "command_parser.h"

// 实例管理（创建/启动/白名单/导入导出等）尚未迁移至 DSCC-SDK 架构，
// 当前版本仅保留命令占位。
namespace instance_commands {

int Execute(const std::string& action, const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);

}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
