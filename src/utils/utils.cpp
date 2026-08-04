#include "utils.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>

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

std::string CanonicalizePath(const std::string& raw) {
  // 先转成绝对路径（相对路径按当前工作目录展开），再对最深的已存在祖先做
  // realpath。不用 Qt：本文件同时编进不链接 Qt 的 utils_contract。
  std::string absolute = raw;
  if (absolute.empty() || absolute.front() != '/') {
    char cwd[PATH_MAX];
    if (::getcwd(cwd, sizeof(cwd)) != nullptr) {
      absolute = std::string(cwd) + "/" + absolute;
    }
  }
  std::string head = absolute;
  std::string tail;
  char buf[PATH_MAX];
  while (true) {
    if (::realpath(head.c_str(), buf) != nullptr) {
      std::string canonical(buf);
      if (!tail.empty()) {
        if (canonical == "/") {
          canonical.clear();
        }
        canonical += tail;
      }
      return canonical;
    }
    const size_t slash = head.find_last_of('/');
    if (slash == std::string::npos || head == "/") {
      return absolute;
    }
    tail = "/" + head.substr(slash + 1) + tail;
    head = slash == 0 ? "/" : head.substr(0, slash);
  }
}

std::string FormatBytes(unsigned long long bytes) {
  static const char* const kUnits[] = {"B", "KB", "MB", "GB", "TB", "PB"};
  constexpr size_t kUnitCount = sizeof(kUnits) / sizeof(kUnits[0]);
  double value = static_cast<double>(bytes);
  size_t unit = 0;
  while (value >= 1024.0 && unit + 1 < kUnitCount) {
    value /= 1024.0;
    ++unit;
  }
  std::stringstream ss;
  if (unit == 0) {
    ss << bytes << " " << kUnits[0];
  } else {
    ss << std::fixed << std::setprecision(1) << value << " " << kUnits[unit];
  }
  return ss.str();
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

bool IsInteractiveStdin() { return isatty(STDIN_FILENO) == 1; }

}  // namespace utils
