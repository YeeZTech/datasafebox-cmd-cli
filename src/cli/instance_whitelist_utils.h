#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_WHITELIST_UTILS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_WHITELIST_UTILS_H_

#include <string>
#include <vector>

#include "db/database.h"
#include "net/api_client.h"

namespace instance_commands {
namespace internal {

struct WhitelistApplyFilesResult {
  bool ok = false;
  std::vector<api_client::Client::ApplyFile> files;
  std::vector<std::string> skipped_virtual_deps;
  std::string error;
};

bool BuildApplyFileFromPath(const std::string& file_path, api_client::Client::ApplyFile& apply_file,
                            std::string& error);

std::string BuildExportApplyFileNameSummary(const std::vector<FileItem>& file_items);

WhitelistApplyFilesResult BuildWhitelistApplyFiles(const std::string& main_path);
WhitelistApplyFilesResult BuildWhitelistApplyFiles(
    const std::string& main_path, const api_client::Client::ApplyFile& main_apply_file);

}  // namespace internal
}  // namespace instance_commands

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_INSTANCE_WHITELIST_UTILS_H_
