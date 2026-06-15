#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_COMMON_H_

#include <optional>
#include <string>

#include "cli/command_support.h"

// Helpers shared by the message command implementations. Internal to this command group.
namespace message_commands {

// 消息时间统一取 created_at，缺省回退到 time 字段（与桌面端一致）。
uint64_t MessageTimestamp(const dscc::MessageInfo& message);

// 按时间倒序返回全部消息。
QList<dscc::MessageInfo> SortedMessages(const cli_support::CommandRuntime& runtime);

// 按消息编号查找。
std::optional<dscc::MessageInfo> FindMessageByCode(const cli_support::CommandRuntime& runtime,
                                                   const std::string& message_code);

}  // namespace message_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_COMMON_H_
