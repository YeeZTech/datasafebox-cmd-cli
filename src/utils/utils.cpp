#include "utils.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <mntent.h>
#include <openssl/sha.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace utils {
namespace {
template <typename IntegerType>
bool TryParseSignedInteger(const std::string& value, IntegerType* out) {
  if (!out) {
    return false;
  }

  const std::string trimmed = Trim(value);
  if (trimmed.empty()) {
    return false;
  }

  errno = 0;
  char* end = nullptr;
  const long long parsed = std::strtoll(trimmed.c_str(), &end, 10);
  if (errno == ERANGE || end == nullptr || *end != '\0') {
    return false;
  }
  if (parsed < static_cast<long long>(std::numeric_limits<IntegerType>::min()) ||
      parsed > static_cast<long long>(std::numeric_limits<IntegerType>::max())) {
    return false;
  }

  *out = static_cast<IntegerType>(parsed);
  return true;
}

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

bool GetMountInfoForResolvedPath(const std::string& path, std::string& mount_point_out,
                                 std::string& source_out) {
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
  mount_point_out = best_mount;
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

bool DecodeNextUtf8CodePoint(const std::string& str, size_t* index, uint32_t* code_point,
                             bool* valid) {
  if (!index || !code_point || *index >= str.size()) {
    return false;
  }

  size_t i = *index;
  unsigned char lead = static_cast<unsigned char>(str[i]);
  auto consume_invalid = [&]() {
    *code_point = static_cast<uint32_t>(lead);
    *index = i + 1;
    if (valid) {
      *valid = false;
    }
    return true;
  };

  if (lead < 0x80) {
    *code_point = static_cast<uint32_t>(lead);
    *index = i + 1;
    if (valid) {
      *valid = true;
    }
    return true;
  }

  int byte_count = 0;
  uint32_t value = 0;
  if ((lead & 0xE0) == 0xC0) {
    byte_count = 2;
    value = static_cast<uint32_t>(lead & 0x1F);
  } else if ((lead & 0xF0) == 0xE0) {
    byte_count = 3;
    value = static_cast<uint32_t>(lead & 0x0F);
  } else if ((lead & 0xF8) == 0xF0) {
    byte_count = 4;
    value = static_cast<uint32_t>(lead & 0x07);
  } else {
    return consume_invalid();
  }

  if (i + static_cast<size_t>(byte_count) > str.size()) {
    return consume_invalid();
  }

  for (int offset = 1; offset < byte_count; ++offset) {
    unsigned char continuation = static_cast<unsigned char>(str[i + static_cast<size_t>(offset)]);
    if ((continuation & 0xC0) != 0x80) {
      return consume_invalid();
    }
    value = (value << 6) | static_cast<uint32_t>(continuation & 0x3F);
  }

  bool is_overlong = (byte_count == 2 && value < 0x80) || (byte_count == 3 && value < 0x800) ||
                     (byte_count == 4 && value < 0x10000);
  bool is_surrogate = value >= 0xD800 && value <= 0xDFFF;
  if (is_overlong || is_surrogate || value > 0x10FFFF) {
    return consume_invalid();
  }

  *code_point = value;
  *index = i + static_cast<size_t>(byte_count);
  if (valid) {
    *valid = true;
  }
  return true;
}

bool IsAllowedDomainNameCodePoint(uint32_t code_point) {
  bool is_alpha =
      (code_point >= static_cast<uint32_t>('a') && code_point <= static_cast<uint32_t>('z')) ||
      (code_point >= static_cast<uint32_t>('A') && code_point <= static_cast<uint32_t>('Z'));
  bool is_digit =
      code_point >= static_cast<uint32_t>('0') && code_point <= static_cast<uint32_t>('9');
  if (is_alpha || is_digit || code_point == static_cast<uint32_t>('_') ||
      code_point == static_cast<uint32_t>('-')) {
    return true;
  }
  return code_point >= 0x4E00 && code_point <= 0x9FFF;
}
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

bool TryParseInt(const std::string& value, int* out) { return TryParseSignedInteger(value, out); }

bool TryParseLongLong(const std::string& value, long long* out) {
  return TryParseSignedInteger(value, out);
}

bool TryParseHexByte(const std::string& value, unsigned char* out) {
  if (!out) {
    return false;
  }

  const std::string trimmed = Trim(value);
  if (trimmed.empty()) {
    return false;
  }

  errno = 0;
  char* end = nullptr;
  const unsigned long parsed = std::strtoul(trimmed.c_str(), &end, 16);
  if (errno == ERANGE || end == nullptr || *end != '\0' ||
      parsed > static_cast<unsigned long>(std::numeric_limits<unsigned char>::max())) {
    return false;
  }

  *out = static_cast<unsigned char>(parsed);
  return true;
}

bool ParsePositiveIntOption(const std::string& value, const std::string& option_name,
                            int default_value, int* out, std::string* error) {
  if (!out) {
    if (error) {
      *error = option_name + " 参数解析失败";
    }
    return false;
  }

  const std::string trimmed = Trim(value);
  if (trimmed.empty()) {
    *out = default_value;
    if (error) {
      error->clear();
    }
    return true;
  }

  int parsed = 0;
  if (!TryParseInt(trimmed, &parsed) || parsed < 1) {
    if (error) {
      *error = option_name + " 必须是正整数";
    }
    return false;
  }

  *out = parsed;
  if (error) {
    error->clear();
  }
  return true;
}

size_t Utf8CodePointCount(const std::string& str) {
  size_t count = 0;
  size_t index = 0;
  while (index < str.size()) {
    uint32_t code_point = 0;
    bool valid = false;
    if (!DecodeNextUtf8CodePoint(str, &index, &code_point, &valid)) {
      break;
    }
    ++count;
  }
  return count;
}

bool ValidateMaxUtf8Length(const std::string& value, size_t max_chars,
                           const std::string& error_message, std::string* error) {
  if (error) {
    error->clear();
  }
  if (Utf8CodePointCount(value) <= max_chars) {
    return true;
  }
  if (error) {
    *error = error_message;
  }
  return false;
}

bool ValidateDomainName(const std::string& name, std::string* error) {
  if (error) {
    error->clear();
  }

  size_t name_length = Utf8CodePointCount(name);
  if (name_length < 2 || name_length > 32) {
    if (error) {
      *error = "名称需在2~32个字符之间";
    }
    return false;
  }

  size_t index = 0;
  while (index < name.size()) {
    uint32_t code_point = 0;
    bool valid = false;
    if (!DecodeNextUtf8CodePoint(name, &index, &code_point, &valid)) {
      break;
    }
    if (!valid || !IsAllowedDomainNameCodePoint(code_point)) {
      if (error) {
        *error = "名称包含非法字符，仅支持中文、英文、数字、_ 和 -";
      }
      return false;
    }
  }

  return true;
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

bool IsBlockDevice(const std::string& path) {
  if (path.empty()) return false;
  struct stat st {};
  if (stat(path.c_str(), &st) != 0) return false;
  return S_ISBLK(st.st_mode);
}

namespace {

std::string DeviceBaseName(const std::string& device_path) {
  const size_t pos = device_path.find_last_of('/');
  return pos == std::string::npos ? device_path : device_path.substr(pos + 1);
}

bool ListDeviceHolders(const std::string& resolved_device, std::vector<std::string>& holders) {
  holders.clear();
  const std::string base = DeviceBaseName(resolved_device);
  if (base.empty()) return false;

  DIR* dir = opendir(("/sys/class/block/" + base + "/holders").c_str());
  if (!dir) return false;

  struct dirent* ent = nullptr;
  while ((ent = readdir(dir)) != nullptr) {
    const char* name = ent->d_name;
    if (!name || std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) {
      continue;
    }
    holders.push_back(std::string("/dev/") + name);
  }
  closedir(dir);
  return !holders.empty();
}

bool FindMountPointForResolvedDevice(const std::string& resolved_device, std::string& mount_point,
                                     int depth) {
  FILE* fp = setmntent("/proc/self/mounts", "r");
  if (!fp) return false;

  struct mntent* ent = nullptr;
  while ((ent = getmntent(fp)) != nullptr) {
    if (!ent->mnt_dir || !ent->mnt_fsname) continue;
    std::string source_device;
    if (!BuildDevicePathFromMountSource(ent->mnt_fsname, source_device)) continue;
    std::string resolved_source;
    if (!ResolvePath(source_device, resolved_source)) continue;
    if (resolved_source == resolved_device) {
      mount_point = ent->mnt_dir;
      break;
    }
  }
  endmntent(fp);
  if (!mount_point.empty()) return true;

  // The device may be mounted indirectly through a device-mapper holder (e.g. an opened LUKS
  // container); follow the holder chain.
  if (depth <= 0) return false;
  std::vector<std::string> holders;
  if (!ListDeviceHolders(resolved_device, holders)) return false;
  for (const auto& holder : holders) {
    std::string resolved_holder;
    if (!ResolvePath(holder, resolved_holder)) {
      resolved_holder = holder;
    }
    if (FindMountPointForResolvedDevice(resolved_holder, mount_point, depth - 1)) {
      return true;
    }
  }
  return false;
}

}  // namespace

bool DeviceHasHolders(const std::string& device_path) {
  if (device_path.empty()) return false;
  std::string resolved_device;
  if (!ResolvePath(device_path, resolved_device)) {
    resolved_device = device_path;
  }
  std::vector<std::string> holders;
  return ListDeviceHolders(resolved_device, holders);
}

bool FindMountPointForDevice(const std::string& device_path, std::string& mount_point) {
  mount_point.clear();
  if (device_path.empty()) return false;

  std::string resolved_device;
  if (!ResolvePath(device_path, resolved_device)) {
    resolved_device = device_path;
  }

  return FindMountPointForResolvedDevice(resolved_device, mount_point, 3);
}

bool GetBlockDeviceVolumeInfo(const std::string& device_path, std::string& volume_id,
                              long long& size_bytes) {
  volume_id.clear();
  size_bytes = 0;
  if (device_path.empty()) return false;

  unsigned long long device_bytes = 0;
  if (!BlockDeviceSizeFromPath(device_path, device_bytes)) {
    return false;
  }
  size_bytes = static_cast<long long>(device_bytes);
  volume_id = UuidFromDevicePath(device_path);
  return true;
}

bool ResolveDiskRootDir(const std::string& disk_value, std::string& root_dir, std::string& error) {
  root_dir.clear();
  error.clear();
  if (disk_value.empty()) {
    error = "实例磁盘路径为空";
    return false;
  }

  std::string resolved;
  if (ResolvePath(NormalizePath(disk_value), resolved) && IsBlockDevice(resolved)) {
    std::string mount_point;
    if (!FindMountPointForDevice(resolved, mount_point)) {
      error = "实例磁盘分区未挂载: " + resolved;
      return false;
    }
    root_dir = mount_point;
    return true;
  }

  root_dir = disk_value;
  return true;
}

bool ResolveRealPath(const std::string& input, std::string& output) {
  if (input.empty()) {
    output.clear();
    return false;
  }
  return ResolvePath(NormalizePath(input), output);
}

bool ResolveMountInfoForPath(const std::string& path, std::string& resolved_path,
                             std::string& mount_point, std::string& mount_source) {
  resolved_path.clear();
  mount_point.clear();
  mount_source.clear();
  if (path.empty()) return false;

  resolved_path = NormalizePath(path);
  if (!ResolvePath(resolved_path, resolved_path)) {
    return false;
  }

  return GetMountInfoForResolvedPath(resolved_path, mount_point, mount_source);
}

bool BuildDevicePathFromMountSource(const std::string& mount_source, std::string& device_path) {
  device_path.clear();
  if (mount_source.empty()) {
    return false;
  }

  const std::string kUuidPrefix = "UUID=";
  if (mount_source.rfind(kUuidPrefix, 0) == 0) {
    const std::string uuid = mount_source.substr(kUuidPrefix.size());
    if (uuid.empty()) {
      return false;
    }
    device_path = "/dev/disk/by-uuid/" + uuid;
    return true;
  }

  if (mount_source.rfind("/dev/", 0) == 0) {
    device_path = NormalizePath(mount_source);
    return true;
  }

  return false;
}

std::string NormalizePath(const std::string& path) {
  std::string result = path;
  std::replace(result.begin(), result.end(), '\\', '/');
  return result;
}

bool IsAbsolutePath(const std::string& path) {
  if (path.empty()) return false;
  return path[0] == '/';
}

bool ExactInputMatches(const std::string& input, const std::string& expected) {
  return input == expected;
}

bool ConfirmExactInput(const std::string& prompt, const std::string& expected) {
  std::cout << prompt << ": ";
  std::string input;
  if (!std::getline(std::cin, input)) {
    return false;
  }
  return ExactInputMatches(input, expected);
}

std::string ReadPassword(const std::string& prompt) {
  std::cout << prompt;
  std::cout.flush();

  std::string password;

  struct termios old_settings, new_settings;
  tcgetattr(STDIN_FILENO, &old_settings);
  new_settings = old_settings;
  new_settings.c_lflag &= ~ECHO;
  tcsetattr(STDIN_FILENO, TCSANOW, &new_settings);

  std::getline(std::cin, password);

  tcsetattr(STDIN_FILENO, TCSANOW, &old_settings);

  std::cout << std::endl;
  return password;
}

}  // namespace utils
