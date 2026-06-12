#include "cli/commands/message/common.h"

namespace message_commands {

const char kCreateInstancePassEvent[] = "MSG_CREATE_INSTANCE_PASS";

const char kWhitelistPassEvent[] = "MSG_ADD_PROCESS_WHITELIST_PASS";

const char kExportPassEvent[] = "MSG_EXPORT_FILE_PASS";

const char kApprovedInstanceMessagePrefix[] = "您的实例化安全域申请“";

const char kApprovedInstanceMessageMiddle[] = "”已被“";

const char kApprovedInstanceMessageSuffix[] = "”审核通过，可在安全域实例详情中进行查看。";

std::string ParseMessageEvent(const std::string& extra_info) {
  if (extra_info.empty()) {
    return "";
  }

  auto extra_obj = json_helper::ParseJsonObject(extra_info);
  auto event_it = extra_obj.find("event");
  if (event_it == extra_obj.end()) {
    return "";
  }
  return event_it->second;
}

std::string PickExtraInfoValue(const std::map<std::string, std::string>& extra_obj,
                               const std::string& key, const std::string& alt) {
  auto it = extra_obj.find(key);
  if (it != extra_obj.end() && !it->second.empty()) {
    return it->second;
  }
  if (!alt.empty()) {
    it = extra_obj.find(alt);
    if (it != extra_obj.end()) {
      return it->second;
    }
  }
  return "";
}

bool ParseApprovedFlag(const std::string& value) {
  return value == "1" || value == "true" || value == "TRUE";
}

bool BuildMessageAutoSubmitTarget(const std::string& extra_info, const std::string& created_at,
                                  services::ApplyAutoSubmitTarget& target) {
  target = {};
  if (extra_info.empty()) {
    return false;
  }

  auto extra_obj = json_helper::ParseJsonObject(extra_info);
  const std::string event = PickExtraInfoValue(extra_obj, "event");
  if (event != kWhitelistPassEvent && event != kExportPassEvent) {
    return false;
  }
  if (!ParseApprovedFlag(PickExtraInfoValue(extra_obj, "isApproved", "is_approved"))) {
    return false;
  }

  target.apply_type = event == kWhitelistPassEvent ? 1 : 2;
  target.domain_code = PickExtraInfoValue(extra_obj, "domainCode", "domain_code");
  target.instance_code = PickExtraInfoValue(extra_obj, "instanceCode", "instance_code");
  target.apply_code = PickExtraInfoValue(extra_obj, "applyCode", "apply_code");
  target.file_code = PickExtraInfoValue(extra_obj, "fileCode", "file_code");
  target.apply_time = created_at;
  return true;
}

std::string ParseMessageInstanceName(const std::string& extra_info) {
  if (extra_info.empty()) {
    return "";
  }

  auto extra_obj = json_helper::ParseJsonObject(extra_info);
  auto instance_name_it = extra_obj.find("instanceName");
  if (instance_name_it != extra_obj.end() && !instance_name_it->second.empty()) {
    return instance_name_it->second;
  }
  instance_name_it = extra_obj.find("instance_name");
  if (instance_name_it != extra_obj.end()) {
    return instance_name_it->second;
  }
  return "";
}

std::string ExtractApprovedInstanceNameFromContent(const std::string& content) {
  if (content.rfind(kApprovedInstanceMessagePrefix, 0) != 0) {
    return "";
  }

  const size_t instance_name_start = std::string(kApprovedInstanceMessagePrefix).size();
  const size_t middle_pos = content.find(kApprovedInstanceMessageMiddle, instance_name_start);
  if (middle_pos == std::string::npos || middle_pos == instance_name_start) {
    return "";
  }

  const size_t reviewer_name_start =
      middle_pos + std::string(kApprovedInstanceMessageMiddle).size();
  const size_t suffix_pos = content.find(kApprovedInstanceMessageSuffix, reviewer_name_start);
  if (suffix_pos == std::string::npos || suffix_pos == reviewer_name_start) {
    return "";
  }
  if (suffix_pos + std::string(kApprovedInstanceMessageSuffix).size() != content.size()) {
    return "";
  }

  return content.substr(instance_name_start, middle_pos - instance_name_start);
}

bool ExtractPendingStartInstanceName(const api_client::Client::MessageListItem& message,
                                     std::string& instance_name) {
  instance_name.clear();
  if (message.read) {
    return false;
  }

  const std::string event = ParseMessageEvent(message.extra_info);
  const std::string content_instance_name = ExtractApprovedInstanceNameFromContent(message.content);
  if (event == kCreateInstancePassEvent) {
    instance_name = ParseMessageInstanceName(message.extra_info);
    if (instance_name.empty()) {
      instance_name = content_instance_name;
    }
    return !instance_name.empty();
  }

  if (!content_instance_name.empty()) {
    instance_name = content_instance_name;
    return true;
  }
  return false;
}

bool ShouldPrintPendingStartHint(Database& db, const std::string& instance_name) {
  if (instance_name.empty()) {
    return false;
  }

  std::string error;
  auto instance = db.GetDomainInstance(instance_name, &error);
  return instance && instance->status != "运行中";
}

std::vector<std::string> CollectPendingStartHintInstances(
    Database& db, const std::vector<api_client::Client::MessageListItem>& messages) {
  std::vector<std::string> instance_names;
  std::set<std::string> seen_instance_names;
  for (const auto& message : messages) {
    std::string instance_name;
    if (!ExtractPendingStartInstanceName(message, instance_name)) {
      continue;
    }
    if (!seen_instance_names.insert(instance_name).second) {
      continue;
    }
    if (!ShouldPrintPendingStartHint(db, instance_name)) {
      continue;
    }
    instance_names.push_back(instance_name);
  }
  return instance_names;
}

void PrintPendingStartHints(const std::vector<std::string>& instance_names) {
  if (instance_names.empty()) {
    return;
  }

  std::cout << std::endl;
  for (const auto& instance_name : instance_names) {
    output::PrintInfo("【消息列表中包含已授权但未启动的安全域实例。请执行 “dv instance start " +
                      instance_name + "” 命令启动该实例，启动成功后方可继续后续业务流程。】");
  }
  std::cout << std::endl;
}

int PrepareMessageRuntime(cli_support::CommandRuntime* runtime, bool require_token,
                          const std::string& missing_token_error) {
  return cli_support::PrepareRuntime(
      runtime, cli_support::RuntimeRequirements(true, require_token, missing_token_error));
}

int UpdateMessageOnBackend(cli_support::CommandRuntime& runtime, const std::string& message_code,
                           int is_read, int is_delete, const std::string& action_text) {
  if (!runtime.api.Enabled()) {
    return 0;
  }
  if (runtime.token.empty() || message_code.empty()) {
    output::PrintError("缺少token或messageCode，无法调用 /api/message/update");
    return 1;
  }
  if (!runtime.api.UpdateMessage(runtime.token, message_code, is_read, is_delete)) {
    output::PrintError("调用后端接口失败: " + action_text);
    return 1;
  }
  return 0;
}

}  // namespace message_commands
