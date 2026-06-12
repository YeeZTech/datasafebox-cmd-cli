#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_COMMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_COMMON_H_

#include <iostream>
#include <set>

#include "cli/auth_commands.h"
#include "cli/command_support.h"
#include "cli/instance_commands.h"
#include "cli/message_commands.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/auto_submit_service.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

// Helpers shared by the message command implementations. Internal to this command group.
namespace message_commands {

std::string ParseMessageEvent(const std::string& extra_info);
std::string PickExtraInfoValue(const std::map<std::string, std::string>& extra_obj,
                               const std::string& key, const std::string& alt = "");
bool ParseApprovedFlag(const std::string& value);
bool BuildMessageAutoSubmitTarget(const std::string& extra_info, const std::string& created_at,
                                  services::ApplyAutoSubmitTarget& target);
std::string ParseMessageInstanceName(const std::string& extra_info);
std::string ExtractApprovedInstanceNameFromContent(const std::string& content);
bool ExtractPendingStartInstanceName(const api_client::Client::MessageListItem& message,
                                     std::string& instance_name);
bool ShouldPrintPendingStartHint(Database& db, const std::string& instance_name);
std::vector<std::string> CollectPendingStartHintInstances(
    Database& db, const std::vector<api_client::Client::MessageListItem>& messages);
void PrintPendingStartHints(const std::vector<std::string>& instance_names);
int PrepareMessageRuntime(cli_support::CommandRuntime* runtime, bool require_token = false,
                          const std::string& missing_token_error = "未找到当前登录用户的 token");
int UpdateMessageOnBackend(cli_support::CommandRuntime& runtime, const std::string& message_code,
                           int is_read, int is_delete, const std::string& action_text);

}  // namespace message_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMANDS_MESSAGE_COMMON_H_
