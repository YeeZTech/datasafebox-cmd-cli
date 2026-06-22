#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_

#include <string>

#include "command_parser.h"

// 安全域实例管理（创建/启动/白名单/导入导出等）。功能逻辑由 DSCC-SDK 承载，
// 本层负责参数解析、创建者/状态校验、交互确认与结果展示。
namespace instance_commands {

int Execute(const std::string& action, const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);

}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
