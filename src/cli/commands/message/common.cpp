#include "cli/commands/message/common.h"

#include <algorithm>

namespace message_commands {

using cli_support::ToQ;

uint64_t MessageTimestamp(const dscc::MessageInfo& message) {
  return message.created_at > 0 ? message.created_at : message.time;
}

QList<dscc::MessageInfo> SortedMessages(const cli_support::CommandRuntime& runtime,
                                        bridge::OpResult* status) {
  QList<dscc::MessageInfo> messages = runtime.bridge.ListMessages(status);
  std::sort(messages.begin(), messages.end(),
            [](const dscc::MessageInfo& a, const dscc::MessageInfo& b) {
              return MessageTimestamp(a) > MessageTimestamp(b);
            });
  return messages;
}

std::optional<dscc::MessageInfo> FindMessageByCode(const cli_support::CommandRuntime& runtime,
                                                   const std::string& message_code) {
  const QString needle = ToQ(message_code).trimmed();
  if (needle.isEmpty()) {
    return std::nullopt;
  }
  const QList<dscc::MessageInfo> messages = runtime.bridge.ListMessages();
  for (const dscc::MessageInfo& message : messages) {
    if (message.message_code == needle) {
      return message;
    }
  }
  return std::nullopt;
}

}  // namespace message_commands
