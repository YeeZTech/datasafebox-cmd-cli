#include "utils.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>

#include <openssl/sha.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <conio.h>
#include <windows.h>
#else
#include <dirent.h>
#include <limits.h>
#if defined(__linux__)
#include <fcntl.h>
#include <linux/fs.h>
#include <mntent.h>
#include <sys/ioctl.h>
#endif
#include <sys/statvfs.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace utils {
namespace {
#ifdef _WIN32
std::wstring Utf8ToWide(const std::string& input) {
  if (input.empty()) return std::wstring();
  int needed = MultiByteToWideChar(CP_UTF8, 0, input.c_str(), -1, nullptr, 0);
  if (needed <= 0) return std::wstring();
  std::wstring output(static_cast<size_t>(needed - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, input.c_str(), -1, output.data(), needed);
  return output;
}

std::string WideToUtf8(const std::wstring& input) {
  if (input.empty()) return std::string();
  int needed = WideCharToMultiByte(CP_UTF8, 0, input.c_str(), -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return std::string();
  std::string output(static_cast<size_t>(needed - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, input.c_str(), -1, output.data(), needed, nullptr, nullptr);
  return output;
}
#endif

#ifndef _WIN32
bool PathHasMountPrefix(const std::string& path, const std::string& mount_point) {
  if (mount_point.empty()) return false;
  if (mount_point == "/") return !path.empty() && path[0] == '/';
  if (path == mount_point) return true;
  if (path.size() <= mount_point.size()) return false;
  return path.compare(0, mount_point.size(), mount_point) == 0 && path[mount_point.size()] == '/';
}

bool ResolvePath(const std::string& input, std::string& out) {
  char resolved[PATH_MAX] = {0};
  if (!realpath(input.c_str(), resolved)) return false;
  out = resolved;
  return true;
}

#if defined(__linux__)
bool GetMountSourceForPath(const std::string& path, std::string& source_out) {
  FILE* fp = setmntent("/proc/self/mounts", "r");
  if (!fp) return false;

  std::string best_mount;
  std::string best_source;
  struct mntent* ent = nullptr;
  while ((ent = getmntent(fp)) != nullptr) {
    if (!ent->mnt_dir || !ent->mnt_fsname) continue;
    std::string mount_point = ent->mnt_dir;
    if (!PathHasMountPrefix(path, mount_point)) continue;
    if (mount_point.size() > best_mount.size()) {
      best_mount = mount_point;
      best_source = ent->mnt_fsname;
    }
  }
  endmntent(fp);

  if (best_source.empty()) return false;
  source_out = best_source;
  return true;
}

bool BlockDeviceSizeFromPath(const std::string& device_path, unsigned long long& size_out) {
  size_out = 0;
  if (device_path.empty()) return false;

  std::string resolved_device;
  if (!ResolvePath(device_path, resolved_device)) {
    resolved_device = device_path;
  }

  int fd = open(resolved_device.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;

  unsigned long long bytes = 0;
  int rc = ioctl(fd, BLKGETSIZE64, &bytes);
  close(fd);
  if (rc != 0 || bytes == 0) return false;

  size_out = bytes;
  return true;
}

std::string UuidFromDevicePath(const std::string& device_path) {
  std::string resolved_device;
  if (!ResolvePath(device_path, resolved_device)) {
    resolved_device = device_path;
  }

  DIR* dir = opendir("/dev/disk/by-uuid");
  if (!dir) return "";

  std::string found_uuid;
  struct dirent* ent = nullptr;
  while ((ent = readdir(dir)) != nullptr) {
    const char* name = ent->d_name;
    if (!name || std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) {
      continue;
    }
    std::string link_path = std::string("/dev/disk/by-uuid/") + name;
    std::string resolved_link;
    if (!ResolvePath(link_path, resolved_link)) continue;
    if (resolved_link == resolved_device) {
      found_uuid = name;
      break;
    }
  }
  closedir(dir);
  return found_uuid;
}
#endif
#endif
}  // namespace

std::string Trim(const std::string& str) {
  size_t start = str.find_first_not_of(" \t\n\r");
  if (start == std::string::npos) return "";
  size_t end = str.find_last_not_of(" \t\n\r");
  return str.substr(start, end - start + 1);
}

std::vector<std::string> Split(const std::string& str, char delimiter) {
  std::vector<std::string> tokens;
  std::stringstream ss(str);
  std::string token;
  while (std::getline(ss, token, delimiter)) {
    if (!token.empty()) {
      tokens.push_back(Trim(token));
    }
  }
  return tokens;
}

std::string Join(const std::vector<std::string>& vec, const std::string& delimiter) {
  std::string result;
  for (size_t i = 0; i < vec.size(); ++i) {
    if (i > 0) result += delimiter;
    result += vec[i];
  }
  return result;
}

std::string ToLower(const std::string& str) {
  std::string result = str;
  std::transform(result.begin(), result.end(), result.begin(), ::tolower);
  return result;
}

std::string GeneratePubKey() {
  static std::random_device rd;
  static std::mt19937 gen(rd());
  static std::uniform_int_distribution<> dis(0, 15);

  const char* hex = "0123456789abcdef";
  std::string key;
  key.reserve(64);
  for (int i = 0; i < 64; ++i) {
    key += hex[dis(gen)];
  }
  return key;
}

std::string GenerateDomainId() {
  auto now =
      std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
  auto ms = now.time_since_epoch().count();
  return "D" + std::to_string(ms);
}

std::string GenerateInstanceId() {
  auto now =
      std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
  auto ms = now.time_since_epoch().count();
  return "I" + std::to_string(ms);
}

std::string StatusToDisplay(const std::string& status) {
  if (status == "running" || status == "0") return "运行中";
  if (status == "deactivated" || status == "closed" || status == "1") return "已关闭";
  if (status == "pending" || status == "2") return "待审核";
  if (status == "rejected" || status == "3") return "已拒绝";
  if (status == "authorized" || status == "4") return "已授权";
  if (status == "finished" || status == "expired" || status == "5") return "已结束";
  return status;
}

std::string PayerToDisplay(const std::string& payer) {
  if (payer == "creator") return "创建者";
  if (payer == "user") return "使用者";
  return payer;
}

std::string GetCurrentTimestamp() {
  auto now = std::chrono::system_clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
  time_t sec = std::chrono::system_clock::to_time_t(now);
  struct tm* tm_info = localtime(&sec);

  std::stringstream ss;
  ss.imbue(std::locale::classic());  // avoid locale thousands separators
  ss << std::setfill('0') << (tm_info->tm_year + 1900) << "-" << std::setw(2)
     << (tm_info->tm_mon + 1) << "-" << std::setw(2) << tm_info->tm_mday << " " << std::setw(2)
     << tm_info->tm_hour << ":" << std::setw(2) << tm_info->tm_min << ":" << std::setw(2)
     << tm_info->tm_sec << "." << std::setw(3) << ms.count();
  return ss.str();
}

std::string CalculateExpiryDate(const std::string& created_at, int duration_months) {
  if (created_at.empty() || duration_months <= 0) return "";

  struct tm tm_info = {};
  // Parse format: YYYY-MM-DD HH:MM:SS
  if (sscanf(created_at.c_str(), "%d-%d-%d %d:%d:%d", &tm_info.tm_year, &tm_info.tm_mon,
             &tm_info.tm_mday, &tm_info.tm_hour, &tm_info.tm_min, &tm_info.tm_sec) < 3) {
    return "";
  }

  tm_info.tm_year -= 1900;
  tm_info.tm_mon -= 1;

  // Add months
  tm_info.tm_mon += duration_months;
  while (tm_info.tm_mon >= 12) {
    tm_info.tm_year++;
    tm_info.tm_mon -= 12;
  }

  // Normalize
  mktime(&tm_info);

  std::stringstream ss;
  ss.imbue(std::locale::classic());  // avoid locale thousands separators
  ss << std::setfill('0') << (tm_info.tm_year + 1900) << "-" << std::setw(2) << (tm_info.tm_mon + 1)
     << "-" << std::setw(2) << tm_info.tm_mday << " " << std::setw(2) << tm_info.tm_hour << ":"
     << std::setw(2) << tm_info.tm_min << ":" << std::setw(2) << tm_info.tm_sec;
  return ss.str();
}

bool FileExists(const std::string& path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}

long long GetFileSize(const std::string& path) {
  struct stat st;
  if (stat(path.c_str(), &st) != 0) return -1;
  return static_cast<long long>(st.st_size);
}

std::string GetFileName(const std::string& path) {
  size_t pos = path.find_last_of("/\\");
  if (pos == std::string::npos) return path;
  return path.substr(pos + 1);
}

std::string GetFileExtension(const std::string& path) {
  std::string filename = GetFileName(path);
  size_t pos = filename.find_last_of('.');
  if (pos == std::string::npos) return "";
  return filename.substr(pos + 1);
}

std::string Sha256File(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) return "";

  SHA256_CTX ctx;
  SHA256_Init(&ctx);

  char buffer[8192];
  while (file.good()) {
    file.read(buffer, sizeof(buffer));
    std::streamsize count = file.gcount();
    if (count > 0) {
      SHA256_Update(&ctx, buffer, static_cast<size_t>(count));
    }
  }

  unsigned char hash[SHA256_DIGEST_LENGTH];
  SHA256_Final(hash, &ctx);

  std::ostringstream oss;
  oss << std::hex << std::setfill('0');
  for (int i = 0; i < SHA256_DIGEST_LENGTH; ++i) {
    oss << std::setw(2) << static_cast<int>(hash[i]);
  }
  return oss.str();
}

bool GetVolumeInfo(const std::string& path, std::string& volume_id, long long& size_bytes) {
  volume_id.clear();
  size_bytes = 0;
  if (path.empty()) return false;

#ifdef _WIN32
  std::string normalized = NormalizePath(path);
  if (!normalized.empty() && normalized.back() != '\\') {
    normalized.push_back('\\');
  }
  std::wstring wpath = Utf8ToWide(normalized);
  if (wpath.empty()) return false;

  WCHAR volume_name[MAX_PATH] = {0};
  if (!GetVolumeNameForVolumeMountPointW(wpath.c_str(), volume_name, MAX_PATH)) {
    return false;
  }
  ULARGE_INTEGER free_bytes_avail = {};
  ULARGE_INTEGER total_bytes = {};
  ULARGE_INTEGER total_free = {};
  if (!GetDiskFreeSpaceExW(wpath.c_str(), &free_bytes_avail, &total_bytes, &total_free)) {
    return false;
  }
  std::string vol = WideToUtf8(volume_name);
  const std::string prefix = "\\\\?\\Volume{";
  if (vol.rfind(prefix, 0) == 0) {
    size_t end = vol.find('}');
    if (end != std::string::npos && end > prefix.size()) {
      volume_id = vol.substr(prefix.size(), end - prefix.size());
    } else {
      volume_id = vol;
    }
  } else {
    volume_id = vol;
  }
  size_bytes = static_cast<long long>(total_bytes.QuadPart);
  return true;
#else
  std::string normalized = NormalizePath(path);
  std::string resolved_path = normalized;
  (void)ResolvePath(normalized, resolved_path);

  struct statvfs fs = {};
  if (statvfs(resolved_path.c_str(), &fs) != 0) {
    return false;
  }
  unsigned long long total_bytes =
      static_cast<unsigned long long>(fs.f_frsize) * static_cast<unsigned long long>(fs.f_blocks);
  volume_id = resolved_path;

#if defined(__linux__)
  std::string mount_source;
  if (GetMountSourceForPath(resolved_path, mount_source) && !mount_source.empty()) {
    unsigned long long device_bytes = 0;
    // /proc/mounts can directly expose UUID=<uuid>
    const std::string UuidPrefix = "UUID=";
    if (mount_source.rfind(UuidPrefix, 0) == 0 && mount_source.size() > UuidPrefix.size()) {
      std::string uuid = mount_source.substr(UuidPrefix.size());
      volume_id = uuid;
      std::string by_uuid_path = "/dev/disk/by-uuid/" + uuid;
      if (BlockDeviceSizeFromPath(by_uuid_path, device_bytes)) {
        total_bytes = device_bytes;
      }
    } else if (mount_source.rfind("/dev/", 0) == 0) {
      std::string uuid = UuidFromDevicePath(mount_source);
      volume_id = uuid.empty() ? mount_source : uuid;
      if (BlockDeviceSizeFromPath(mount_source, device_bytes)) {
        total_bytes = device_bytes;
      }
    } else {
      volume_id = mount_source;
    }
  }
#endif

  size_bytes = static_cast<long long>(total_bytes);
  return true;
#endif
}

std::string NormalizePath(const std::string& path) {
  std::string result = path;
#ifdef _WIN32
  std::replace(result.begin(), result.end(), '/', '\\');
#else
  std::replace(result.begin(), result.end(), '\\', '/');
#endif
  return result;
}

bool IsAbsolutePath(const std::string& path) {
  if (path.empty()) return false;
#ifdef _WIN32
  return (path.length() >= 2 && path[1] == ':') ||
         (path.length() >= 2 && path[0] == '\\' && path[1] == '\\');
#else
  return path[0] == '/';
#endif
}

std::string ReadPassword(const std::string& prompt) {
  std::cout << prompt;
  std::cout.flush();

  std::string password;

#ifdef _WIN32
  char ch;
  while ((ch = _getch()) != '\r' && ch != '\n') {
    if (ch == 3) {  // Ctrl+C
      std::cout << std::endl;
      std::exit(1);
    }
    if (ch == '\b' || ch == 127) {
      if (!password.empty()) {
        password.pop_back();
      }
    } else if (ch >= 32) {
      password += ch;
    }
  }
#else
  struct termios old_settings, new_settings;
  tcgetattr(STDIN_FILENO, &old_settings);
  new_settings = old_settings;
  new_settings.c_lflag &= ~ECHO;
  tcsetattr(STDIN_FILENO, TCSANOW, &new_settings);

  std::getline(std::cin, password);

  tcsetattr(STDIN_FILENO, TCSANOW, &old_settings);
#endif

  std::cout << std::endl;
  return password;
}

}  // namespace utils
