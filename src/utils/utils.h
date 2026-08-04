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

// 输入校验的**前置副本**。规则的权威定义在 CoreLib 的 dscc/core/ops/validation.h，
// 并由 OpTask 在提交前强制执行——绕过这里并不能让非法输入落到后端。
//
// 之所以还留一份：dv 与 dvwebd 都不链接 CoreLib（瘦客户端），拿不到那个函数；
// 而"敲完就报错"比"提交一轮 RPC 再拿回一句英文 Notification"体验好得多。
// 改规则时两边必须一起改，test/utils_contract.cpp 里的用例负责钉住这一点。
bool ValidateMaxUtf8Length(const std::string& value, size_t max_chars,
                           const std::string& error_message, std::string* error = nullptr);
bool ValidateDomainName(const std::string& name, std::string* error = nullptr);

// Console input utilities
std::string ReadPassword(const std::string& prompt);

// 标准输入是否连着终端。用来区分"能弹确认提示"与"脚本/管道调用"——后者不能阻塞等待
// 输入，只能要求调用方显式给出选择。
bool IsInteractiveStdin();
}  // namespace utils

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_
