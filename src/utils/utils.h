#ifndef DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_
#define DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_

#include <cstddef>
#include <string>
#include <vector>

namespace utils {
// String utilities
std::string Trim(const std::string& str);
std::vector<std::string> Split(const std::string& str, char delimiter);
std::string Join(const std::vector<std::string>& vec, const std::string& delimiter);
std::string ToLower(const std::string& str);
bool TryParseInt(const std::string& value, int* out);
bool TryParseLongLong(const std::string& value, long long* out);
bool ParsePositiveIntOption(const std::string& value, const std::string& option_name,
                            int default_value, int* out, std::string* error = nullptr);
size_t Utf8CodePointCount(const std::string& str);
bool ValidateMaxUtf8Length(const std::string& value, size_t max_chars,
                           const std::string& error_message, std::string* error = nullptr);
bool ValidateDomainName(const std::string& name, std::string* error = nullptr);

// Console input utilities
std::string ReadPassword(const std::string& prompt);
}  // namespace utils

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_
