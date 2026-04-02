#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_

#include <functional>
#include <string>

#include "command_parser.h"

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

struct DeleteFormatHooks {
  std::function<bool(const std::string&, DeleteFormatTarget&, std::string&)> resolve_format_target;
  std::function<bool(const std::string&, std::string&)> unmount_mount_point;
  std::function<bool(const std::string&, std::string&)> format_device_ext4;
  std::function<bool(int, std::string&)> remove_trammel_domain;
};

struct StartHooks {
  std::function<bool(const std::string&, int&, std::string&)> add_trammel_domain;
  std::function<bool(int, std::string&)> remove_trammel_domain;
};

struct SubmitHooks {
  std::function<bool(const std::string&, const std::string&, std::string&)> add_file_whitelist;
  std::function<bool(int, const std::string&, const std::string&, std::string&)>
      add_proc_whitelist;
};

void SetDeleteFormatHooksForTest(const DeleteFormatHooks& hooks);
void ResetDeleteFormatHooksForTest();
void SetStartHooksForTest(const StartHooks& hooks);
void ResetStartHooksForTest();
void SetSubmitHooksForTest(const SubmitHooks& hooks);
void ResetSubmitHooksForTest();

}  // namespace internal
}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_COMMANDS_H_
