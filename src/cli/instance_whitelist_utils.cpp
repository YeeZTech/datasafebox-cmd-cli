#include "instance_whitelist_utils.h"

#include <cerrno>
#include <cstring>
#include <set>
#include <sstream>

#include <limits.h>
#include <sys/wait.h>
#include <unistd.h>

#include "utils/utils.h"

namespace instance_commands {
namespace internal {
namespace {

bool ResolveWhitelistRealPath(const std::string& path, std::string& resolved_path,
                              std::string& error) {
  error.clear();
  char resolved[PATH_MAX] = {0};
  if (!realpath(path.c_str(), resolved)) {
    error = "解析真实路径失败: " + path + ": " + std::string(std::strerror(errno));
    return false;
  }
  resolved_path = utils::NormalizePath(resolved);
  return true;
}

bool RunLddCommand(const std::string& path, std::string& output, int& exit_code,
                   std::string& error) {
  output.clear();
  exit_code = -1;
  error.clear();

  const char* ldd_path = "/usr/bin/ldd";
  if (!utils::FileExists(ldd_path)) {
    error = "未找到 /usr/bin/ldd";
    return false;
  }

  int pipefd[2] = {-1, -1};
  if (pipe(pipefd) != 0) {
    error = "创建管道失败: " + std::string(std::strerror(errno));
    return false;
  }

  pid_t pid = fork();
  if (pid < 0) {
    int saved_errno = errno;
    close(pipefd[0]);
    close(pipefd[1]);
    error = "创建子进程失败: " + std::string(std::strerror(saved_errno));
    return false;
  }

  if (pid == 0) {
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[0]);
    close(pipefd[1]);
    execl(ldd_path, "ldd", "--", path.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }

  close(pipefd[1]);
  char buffer[4096];
  while (true) {
    ssize_t count = read(pipefd[0], buffer, sizeof(buffer));
    if (count > 0) {
      output.append(buffer, static_cast<size_t>(count));
      continue;
    }
    if (count == 0) {
      break;
    }
    if (errno == EINTR) {
      continue;
    }

    int saved_errno = errno;
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    error = "读取 /usr/bin/ldd 输出失败: " + std::string(std::strerror(saved_errno));
    return false;
  }
  close(pipefd[0]);

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      error = "等待 /usr/bin/ldd 结束失败: " + std::string(std::strerror(errno));
      return false;
    }
  }

  if (WIFEXITED(status)) {
    exit_code = WEXITSTATUS(status);
  } else {
    error = "/usr/bin/ldd 异常退出";
    return false;
  }
  return true;
}

std::string ExtractLddPathToken(const std::string& text) {
  std::string token = utils::Trim(text);
  size_t marker_pos = token.find(" (");
  if (marker_pos == std::string::npos) {
    marker_pos = token.find_first_of(" \t");
  }
  if (marker_pos != std::string::npos) {
    token = token.substr(0, marker_pos);
  }
  return utils::Trim(token);
}

void AppendUniqueEntry(std::vector<std::string>& values, std::set<std::string>& seen,
                       const std::string& value) {
  if (!value.empty() && seen.insert(value).second) {
    values.push_back(value);
  }
}

std::string DisplayExportApplyFileName(const FileItem& item) {
  if (!item.file_name.empty()) {
    return item.file_name;
  }
  if (!item.file_path.empty()) {
    return utils::GetFileName(item.file_path);
  }
  return "-";
}

bool CollectLinuxDynamicDependencyPaths(const std::string& executable_path,
                                        std::vector<std::string>& dependency_paths,
                                        std::vector<std::string>& skipped_virtual_deps,
                                        std::string& error) {
  dependency_paths.clear();
  skipped_virtual_deps.clear();
  error.clear();

  std::string ldd_output;
  int exit_code = 0;
  if (!RunLddCommand(executable_path, ldd_output, exit_code, error)) {
    return false;
  }

  bool no_dependency_executable = false;
  std::set<std::string> skipped_seen;
  std::stringstream ss(ldd_output);
  std::string raw_line;
  while (std::getline(ss, raw_line)) {
    if (!raw_line.empty() && raw_line.back() == '\r') {
      raw_line.pop_back();
    }

    std::string line = utils::Trim(raw_line);
    if (line.empty()) {
      continue;
    }
    if (line.rfind("ldd:", 0) == 0) {
      continue;
    }

    if (line.find("not a dynamic executable") != std::string::npos ||
        line.find("statically linked") != std::string::npos) {
      no_dependency_executable = true;
      continue;
    }

    size_t not_found_pos = line.find("=> not found");
    if (not_found_pos != std::string::npos) {
      std::string dep_name = utils::Trim(line.substr(0, not_found_pos));
      error = "动态依赖未找到: " + (dep_name.empty() ? line : dep_name);
      return false;
    }

    std::string candidate_path;
    size_t arrow_pos = line.find("=>");
    if (arrow_pos != std::string::npos) {
      std::string dep_name = utils::Trim(line.substr(0, arrow_pos));
      std::string right = utils::Trim(line.substr(arrow_pos + 2));
      if (!right.empty() && right[0] == '/') {
        candidate_path = ExtractLddPathToken(right);
      } else {
        AppendUniqueEntry(skipped_virtual_deps, skipped_seen, dep_name.empty() ? line : dep_name);
        continue;
      }
    } else if (!line.empty() && line[0] == '/') {
      candidate_path = ExtractLddPathToken(line);
    } else {
      std::string virtual_name = line;
      size_t marker_pos = virtual_name.find(" (");
      if (marker_pos != std::string::npos) {
        virtual_name = virtual_name.substr(0, marker_pos);
      }
      AppendUniqueEntry(skipped_virtual_deps, skipped_seen, utils::Trim(virtual_name));
      continue;
    }

    std::string resolved_dep_path;
    if (!ResolveWhitelistRealPath(candidate_path, resolved_dep_path, error)) {
      return false;
    }
    dependency_paths.push_back(resolved_dep_path);
  }

  if (exit_code != 0 && !no_dependency_executable) {
    error = "调用 /usr/bin/ldd 失败(exitCode=" + std::to_string(exit_code) + ")";
    std::string output_summary = utils::Trim(ldd_output);
    if (!output_summary.empty()) {
      error += ": " + output_summary;
    }
    return false;
  }

  return true;
}

}  // namespace

bool BuildApplyFileFromPath(const std::string& file_path, api_client::Client::ApplyFile& apply_file,
                            std::string& error) {
  error.clear();
  if (!utils::FileExists(file_path)) {
    error = "文件不存在: " + file_path;
    return false;
  }

  long long size = utils::GetFileSize(file_path);
  if (size < 0) {
    error = "无法获取文件大小: " + file_path;
    return false;
  }

  std::string hash = utils::Sha256File(file_path);
  if (hash.empty()) {
    error = "计算文件hash失败: " + file_path;
    return false;
  }

  apply_file.file_name = utils::GetFileName(file_path);
  apply_file.file_path = file_path;
  apply_file.file_hash = hash;
  apply_file.file_size = size;
  return true;
}

std::string BuildExportApplyFileNameSummary(const std::vector<FileItem>& file_items) {
  if (file_items.empty()) {
    return "-";
  }

  std::vector<std::string> display_names;
  const size_t summary_count = std::min<size_t>(2, file_items.size());
  display_names.reserve(summary_count);
  for (size_t i = 0; i < summary_count; ++i) {
    display_names.push_back(DisplayExportApplyFileName(file_items[i]));
  }

  std::string summary = utils::Join(display_names, "、");
  if (file_items.size() > summary_count) {
    summary += "...";
  }
  return summary.empty() ? "-" : summary;
}

WhitelistApplyFilesResult BuildWhitelistApplyFiles(
    const std::string& main_path, const api_client::Client::ApplyFile& main_apply_file) {
  WhitelistApplyFilesResult result;

  const std::string normalized_main_path = utils::NormalizePath(main_path);
  if (normalized_main_path.empty()) {
    result.error = "文件路径不能为空";
    return result;
  }

  std::string resolved_main_path;
  if (!ResolveWhitelistRealPath(normalized_main_path, resolved_main_path, result.error)) {
    return result;
  }

  api_client::Client::ApplyFile main_request_file = main_apply_file;
  main_request_file.file_path = normalized_main_path;
  main_request_file.file_name = utils::GetFileName(normalized_main_path);
  main_request_file.is_master = 1;
  result.files.push_back(main_request_file);

  std::set<std::string> seen_paths;
  seen_paths.insert(normalized_main_path);
  seen_paths.insert(resolved_main_path);

  std::vector<std::string> dependency_paths;
  if (!CollectLinuxDynamicDependencyPaths(resolved_main_path, dependency_paths,
                                          result.skipped_virtual_deps, result.error)) {
    return result;
  }

  for (const auto& dependency_path : dependency_paths) {
    if (!seen_paths.insert(dependency_path).second) {
      continue;
    }

    api_client::Client::ApplyFile dependency_file;
    if (!BuildApplyFileFromPath(dependency_path, dependency_file, result.error)) {
      return result;
    }
    dependency_file.is_master = 0;
    result.files.push_back(dependency_file);
  }

  result.ok = true;
  return result;
}

WhitelistApplyFilesResult BuildWhitelistApplyFiles(const std::string& main_path) {
  WhitelistApplyFilesResult result;

  api_client::Client::ApplyFile main_apply_file;
  if (!BuildApplyFileFromPath(utils::NormalizePath(main_path), main_apply_file, result.error)) {
    return result;
  }

  return BuildWhitelistApplyFiles(main_path, main_apply_file);
}

}  // namespace internal
}  // namespace instance_commands
