#include "database_path.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <vector>

#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "database_path_internal.h"

namespace {
constexpr const char* kAppDataRelativePath = "/.local/share/yeeztech/datasafebox-client";
constexpr const char* kAnonymousScopeRelativePath =
    "/.local/share/yeeztech/datasafebox-client/anonymous";
constexpr const char* kUsersScopeRelativePath = "/.local/share/yeeztech/datasafebox-client/users/";
constexpr const char* kDvConfigRelativePath = "/.dv";
constexpr const char* kConfigFileName = "/config.yaml";
constexpr const char* kSessionFileName = "/session";

// Real MD5 to match Qt's QCryptographicHash::Md5 output
uint32_t LeftRotate(uint32_t x, uint32_t c) { return (x << c) | (x >> (32 - c)); }

std::string ComputeMd5Hash(const std::string& input) {
  // Constants per RFC 1321
  uint32_t h0 = 0x67452301;
  uint32_t h1 = 0xefcdab89;
  uint32_t h2 = 0x98badcfe;
  uint32_t h3 = 0x10325476;

  // Pre-processing
  std::vector<uint8_t> msg(input.begin(), input.end());
  msg.push_back(0x80);
  while ((msg.size() % 64) != 56) {
    msg.push_back(0x00);
  }
  uint64_t bit_len = static_cast<uint64_t>(input.size()) * 8;
  for (int i = 0; i < 8; ++i) {
    msg.push_back(static_cast<uint8_t>(bit_len >> (8 * i)));
  }

  static const uint32_t K[] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613,
      0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193,
      0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d,
      0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
      0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122,
      0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
      0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244,
      0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
      0xeb86d391};

  static const uint32_t S[] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                               5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                               4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                               6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

  for (size_t offset = 0; offset < msg.size(); offset += 64) {
    uint32_t w[16];
    for (int i = 0; i < 16; ++i) {
      w[i] = (msg[offset + i * 4]) | (msg[offset + i * 4 + 1] << 8) |
             (msg[offset + i * 4 + 2] << 16) | (msg[offset + i * 4 + 3] << 24);
    }

    uint32_t a = h0;
    uint32_t b = h1;
    uint32_t c = h2;
    uint32_t d = h3;

    for (int i = 0; i < 64; ++i) {
      uint32_t f, g;
      if (i < 16) {
        f = (b & c) | ((~b) & d);
        g = i;
      } else if (i < 32) {
        f = (d & b) | ((~d) & c);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        f = b ^ c ^ d;
        g = (3 * i + 5) % 16;
      } else {
        f = c ^ (b | (~d));
        g = (7 * i) % 16;
      }
      uint32_t tmp = d;
      d = c;
      c = b;
      b = b + LeftRotate(a + f + K[i] + w[g], S[i]);
      a = tmp;
    }

    h0 += a;
    h1 += b;
    h2 += c;
    h3 += d;
  }

  std::ostringstream oss;
  auto append_hex = [&oss](uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      uint8_t byte = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
      oss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(byte);
    }
  };
  append_hex(h0);
  append_hex(h1);
  append_hex(h2);
  append_hex(h3);
  return oss.str();
}

std::string GetHomeDir() {
  const char* home = getenv("HOME");
  if (home) return std::string(home);

  struct passwd* pw = getpwuid(getuid());
  if (pw) return std::string(pw->pw_dir);

  return "/tmp";
}

std::string GetDvConfigDir() { return GetHomeDir() + kDvConfigRelativePath; }

std::string GetSessionFilePath() { return GetDvConfigDir() + kSessionFileName; }

bool EnsureDirectoryExistsImpl(const std::string& path) {
  std::string current;
  for (size_t i = 0; i < path.length(); ++i) {
    current += path[i];
    if (path[i] != '/') {
      continue;
    }
    if (current == "/") {
      continue;
    }

    struct stat st;
    if (stat(current.c_str(), &st) != 0) {
      if (mkdir(current.c_str(), 0755) != 0 && errno != EEXIST) {
        return false;
      }
    }
  }

  if (!current.empty() && current.back() != '/') {
    struct stat st;
    if (stat(current.c_str(), &st) != 0) {
      if (mkdir(current.c_str(), 0755) != 0 && errno != EEXIST) {
        return false;
      }
    }
  }

  return true;
}

std::string ReadFirstLine(const std::string& path) {
  std::ifstream file(path);
  if (!file.is_open()) {
    return "";
  }

  std::string value;
  std::getline(file, value);
  return value;
}

bool WriteSingleLine(const std::string& path, const std::string& value) {
  const size_t split = path.find_last_of('/');
  if (split != std::string::npos && !EnsureDirectoryExistsImpl(path.substr(0, split))) {
    return false;
  }

  std::ofstream file(path);
  if (!file.is_open()) {
    return false;
  }

  file << value;
  return true;
}

bool ClearFile(const std::string& path) {
  return std::remove(path.c_str()) == 0 || errno == ENOENT;
}

std::string GetSecurityDomainsDatabaseFileName() {
  return ComputeMd5Hash("SecurityDomainsDB") + ".sqlite";
}

std::string GetSecurityDomainsDatabaseInfoFileName() {
  return ComputeMd5Hash("SecurityDomainsDB") + ".ini";
}

std::string GetScopeRootPath(const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return GetHomeDir() + kAnonymousScopeRelativePath;
  }

  return GetHomeDir() + kUsersScopeRelativePath + ComputeMd5Hash(auth_user_id);
}

std::string GetDatabaseDirForScopeRoot(const std::string& scope_root) {
  return scope_root + "/QML/OfflineStorage/Databases";
}
}  // namespace

namespace database_path {
namespace internal {

std::string ReadSessionAuthUserId() { return ReadFirstLine(GetSessionFilePath()); }

bool WriteSessionAuthUserId(const std::string& auth_user_id) {
  return WriteSingleLine(GetSessionFilePath(), auth_user_id);
}

bool ClearSessionAuthUserId() { return ClearFile(GetSessionFilePath()); }

}  // namespace internal
}  // namespace database_path

namespace database_path {

std::string GetAppDataPath() { return GetHomeDir() + kAppDataRelativePath; }

std::string GetDatabaseDir() {
  return GetDatabaseDirForAuthUserId(internal::ReadSessionAuthUserId());
}

std::string GetDatabasePath() {
  return GetDatabasePathForAuthUserId(internal::ReadSessionAuthUserId());
}

std::string GetDatabaseInfoPath() {
  return GetDatabaseInfoPathForAuthUserId(internal::ReadSessionAuthUserId());
}

std::string GetDatabaseDirForAuthUserId(const std::string& auth_user_id) {
  return GetDatabaseDirForScopeRoot(GetScopeRootPath(auth_user_id));
}

std::string GetDatabasePathForAuthUserId(const std::string& auth_user_id) {
  return GetDatabaseDirForAuthUserId(auth_user_id) + "/" + GetSecurityDomainsDatabaseFileName();
}

std::string GetDatabaseInfoPathForAuthUserId(const std::string& auth_user_id) {
  return GetDatabaseDirForAuthUserId(auth_user_id) + "/" + GetSecurityDomainsDatabaseInfoFileName();
}

bool EnsureDirectoryExists(const std::string& path) { return EnsureDirectoryExistsImpl(path); }

std::string GetConfigPath() { return GetDvConfigDir() + kConfigFileName; }

std::string GetSessionPath() { return GetSessionFilePath(); }

std::string GetSentryCacheDir() { return GetAppDataPath() + "/sentry"; }

}  // namespace database_path
