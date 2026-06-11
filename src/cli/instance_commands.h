#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_

#include <functional>
#include <string>

#include "command_parser.h"
#include "db/database.h"
#include "net/api_client.h"

namespace instance_commands {
int Execute(const std::string& action, const CommandOptions& options);

int Create(const CommandOptions& options);
int List(const CommandOptions& options);
int Show(const CommandOptions& options);
int Start(const CommandOptions& options);
int DeleteInstance(const CommandOptions& options);
int AddWhitelist(const CommandOptions& options);
int RemoveWhitelist(const CommandOptions& options);
int ImportFile(const CommandOptions& options);
int ExportFile(const CommandOptions& options);

void PrintHelp();
void PrintActionHelp(const std::string& action);

namespace internal {

struct DeleteFormatTarget {
  std::string resolved_path;
  std::string mount_point;
  std::string mount_source;
  std::string device_path;
};

struct CreateDiskTarget {
  std::string device_path;
  std::string volume_id;
  long long volume_size_bytes = 0;
};

struct CreateDiskHooks {
  std::function<bool(const std::string&, CreateDiskTarget&, std::string&)>
      resolve_create_disk_target;
};

struct DeleteFormatHooks {
  std::function<bool(const std::string&, DeleteFormatTarget&, std::string&)> resolve_format_target;
  std::function<bool(const std::string&, std::string&)> unmount_mount_point;
  std::function<bool(const std::string&, std::string&)> format_device_ext4;
  std::function<bool(int, std::string&)> remove_trammel_domain;
};

struct InstanceMountState {
  std::string mount_point;
  std::string mapper_name;
  bool mounted_here = false;
  bool opened_here = false;
  bool luks_formatted = false;
};

struct StartHooks {
  std::function<bool(const std::string&, int&, std::string&)> add_trammel_domain;
  std::function<bool(int, std::string&)> remove_trammel_domain;
  // (disk_path, instance_code, domain_private_key_hex, state, error)
  std::function<bool(const std::string&, const std::string&, const std::string&,
                     InstanceMountState&, std::string&)>
      mount_instance_device;
};

struct SubmitHooks {
  std::function<bool(const std::string&, const std::string&, std::string&)> add_file_whitelist;
  std::function<bool(int, const std::string&, const std::string&, std::string&)> add_proc_whitelist;
};

struct AutoSubmitResultEntry {
  std::string apply_type_label;
  std::string apply_code;
  std::string file_code;
  std::string name;
  std::string path;
  std::string apply_time;
  std::string failure_reason;
};

struct AutoSubmitSummary {
  std::vector<AutoSubmitResultEntry> success_entries;
  std::vector<AutoSubmitResultEntry> failure_entries;

  bool HasAttempts() const { return !success_entries.empty() || !failure_entries.empty(); }
};

struct ApplyAutoSubmitTarget {
  int apply_type = 0;
  std::string domain_code;
  std::string instance_code;
  std::string apply_code;
  std::string file_code;
  std::string apply_time;
};

void SetDeleteFormatHooksForTest(const DeleteFormatHooks& hooks);
void ResetDeleteFormatHooksForTest();
void SetCreateDiskHooksForTest(const CreateDiskHooks& hooks);
void ResetCreateDiskHooksForTest();
void SetStartHooksForTest(const StartHooks& hooks);
void ResetStartHooksForTest();
void SetSubmitHooksForTest(const SubmitHooks& hooks);
void ResetSubmitHooksForTest();
void PrintAutoSubmitSummary(const AutoSubmitSummary& summary);
bool AutoSubmitApplyTarget(Database& db, api_client::Client& api, const std::string& token,
                           const std::string& current_user, const ApplyAutoSubmitTarget& target,
                           AutoSubmitSummary& summary);

}  // namespace internal
}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
