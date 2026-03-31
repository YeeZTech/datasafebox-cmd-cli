#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include <limits.h>
#include <unistd.h>

#include "cli/instance_whitelist_utils.h"
#include "utils/utils.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

class TempSymlinkDir {
 public:
  TempSymlinkDir() {
    char dir_template[] = "/tmp/dv-whitelist-XXXXXX";
    char* created = mkdtemp(dir_template);
    if (created != nullptr) {
      dir_ = created;
    }
  }

  ~TempSymlinkDir() {
    if (!alias_path_.empty()) {
      unlink(alias_path_.c_str());
    }
    if (!dir_.empty()) {
      rmdir(dir_.c_str());
    }
  }

  bool ok() const { return !dir_.empty(); }

  const std::string& dir() const { return dir_; }

  bool CreateAliasTo(const std::string& target, const std::string& alias_name, std::string& error) {
    alias_path_ = dir_ + "/" + alias_name;
    if (symlink(target.c_str(), alias_path_.c_str()) != 0) {
      error = "failed to create symlink: " + std::string(std::strerror(errno));
      return false;
    }
    return true;
  }

  const std::string& alias_path() const { return alias_path_; }

 private:
  std::string dir_;
  std::string alias_path_;
};

bool ResolveRealPath(const std::string& path, std::string& resolved) {
  char buffer[PATH_MAX] = {0};
  if (!realpath(path.c_str(), buffer)) {
    return false;
  }
  resolved = utils::NormalizePath(buffer);
  return true;
}

std::string ChooseDynamicExecutable() {
  const std::vector<std::string> candidates = {"/bin/ls", "/usr/bin/env", "/bin/cat"};
  for (const auto& candidate : candidates) {
    if (utils::FileExists(candidate)) {
      return candidate;
    }
  }
  return "";
}

FileItem MakeFileItem(const std::string& file_name, const std::string& file_path) {
  FileItem item;
  item.file_name = file_name;
  item.file_path = file_path;
  return item;
}

}  // namespace

int main() {
  {
    const std::vector<FileItem> items;
    CHECK_OR_FAIL(instance_commands::internal::BuildExportApplyFileNameSummary(items) == "-",
                  "empty export apply summary should be dash");
  }

  {
    const std::vector<FileItem> items = {MakeFileItem("report.txt", "/tmp/report.txt")};
    CHECK_OR_FAIL(
        instance_commands::internal::BuildExportApplyFileNameSummary(items) == "report.txt",
        "single file summary should use file_name");
  }

  {
    const std::vector<FileItem> items = {MakeFileItem("", "/tmp/alpha.csv")};
    CHECK_OR_FAIL(
        instance_commands::internal::BuildExportApplyFileNameSummary(items) == "alpha.csv",
        "single file summary should fall back to basename");
  }

  {
    const std::vector<FileItem> items = {MakeFileItem("alpha.csv", "/tmp/alpha.csv"),
                                         MakeFileItem("beta.csv", "/tmp/beta.csv")};
    CHECK_OR_FAIL(instance_commands::internal::BuildExportApplyFileNameSummary(items) ==
                      "alpha.csv、beta.csv",
                  "two file summary should join with ideographic comma");
  }

  {
    const std::vector<FileItem> items = {MakeFileItem("alpha.csv", "/tmp/alpha.csv"),
                                         MakeFileItem("", "/tmp/beta.csv"),
                                         MakeFileItem("gamma.csv", "/tmp/gamma.csv")};
    CHECK_OR_FAIL(instance_commands::internal::BuildExportApplyFileNameSummary(items) ==
                      "alpha.csv、beta.csv...",
                  "three file summary should keep first two names and append ellipsis");
  }

  {
    const std::vector<FileItem> items = {MakeFileItem("second.csv", "/tmp/second.csv"),
                                         MakeFileItem("first.csv", "/tmp/first.csv"),
                                         MakeFileItem("third.csv", "/tmp/third.csv")};
    CHECK_OR_FAIL(instance_commands::internal::BuildExportApplyFileNameSummary(items) ==
                      "second.csv、first.csv...",
                  "file summary should preserve input order");
  }

  const std::string target = ChooseDynamicExecutable();
  CHECK_OR_FAIL(!target.empty(), "no executable candidate available");

  TempSymlinkDir fixture;
  CHECK_OR_FAIL(fixture.ok(), "failed to create temporary directory");

  std::string create_error;
  CHECK_OR_FAIL(fixture.CreateAliasTo(target, "python3-alias", create_error), create_error);

  const auto result = instance_commands::internal::BuildWhitelistApplyFiles(fixture.alias_path());
  CHECK_OR_FAIL(result.ok, "BuildWhitelistApplyFiles failed: " + result.error);
  CHECK_OR_FAIL(result.files.size() > 1, "expected master file plus dynamic dependencies");

  const auto& main_file = result.files.front();
  CHECK_OR_FAIL(main_file.is_master == 1, "master file should be marked as is_master=1");
  CHECK_OR_FAIL(main_file.file_path == fixture.alias_path(),
                "master file path should preserve the symlink alias path");
  CHECK_OR_FAIL(main_file.file_name == "python3-alias",
                "master file name should preserve the symlink alias basename");

  std::string resolved_alias;
  CHECK_OR_FAIL(ResolveRealPath(fixture.alias_path(), resolved_alias),
                "failed to resolve alias real path");
  CHECK_OR_FAIL(resolved_alias != fixture.alias_path(),
                "test alias should resolve to a different real path");

  for (size_t i = 1; i < result.files.size(); ++i) {
    const auto& dependency = result.files[i];
    CHECK_OR_FAIL(dependency.is_master == 0, "dependency should be marked as is_master=0");
    CHECK_OR_FAIL(dependency.file_path != fixture.alias_path(),
                  "dependency path should not preserve the alias path");

    std::string resolved_dependency;
    CHECK_OR_FAIL(ResolveRealPath(dependency.file_path, resolved_dependency),
                  "failed to resolve dependency real path");
    CHECK_OR_FAIL(dependency.file_path == resolved_dependency,
                  "dependency path should already be a real path");
  }

  return 0;
}
