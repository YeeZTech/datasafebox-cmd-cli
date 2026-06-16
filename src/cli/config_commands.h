#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_CONFIG_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_CONFIG_COMMANDS_H_

#include <string>

#include "command_parser.h"

// 环境配置命令组 (dv config)：切换/查看 test/prod 默认环境。无需登录。
namespace config_commands {

int Execute(const std::string& action, const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);

}  // namespace config_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_CONFIG_COMMANDS_H_
