#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_TRANSFER_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_TRANSFER_COMMANDS_H_

#include <string>

#include "command_parser.h"

// 加密文件点对点传输命令组 (dv transfer)：凭控制台生成的 6 位取件码，经 WebRTC
// DataChannel 从数据安全柜控制台直接取回 .sealed 文件，替代 U 盘 / scp 搬运。
namespace transfer_commands {

int Execute(const std::string& action, const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);

}  // namespace transfer_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_TRANSFER_COMMANDS_H_
