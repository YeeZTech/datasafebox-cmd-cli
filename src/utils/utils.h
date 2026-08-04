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

// 规范化路径，但**不要求路径存在**：对最深的已存在祖先做 realpath（解开符号链接）
// 后再拼回不存在的尾段。
//
// 白名单/导入路径必须解符号链接后再提交：内核比对的是 d_path(exe_file) 的结果，
// /usr/bin/python3 -> python3.8 这类软链不解开就会因 strcmp 不等而不被识别。
//
// 权威实现在 CoreLib（dscc::storage 的路径处理，守护进程侧用那一份）；瘦客户端
// 不链接 CoreLib，只能自带这一份。放在 utils 而不是各命令组，是因为它此前在
// instance/common.cpp 与 daemon/fs_browser.cpp 里有两份逐字相同的副本。
std::string CanonicalizePath(const std::string& raw);

// 字节数的人类可读展示（"512 B" / "1.5 GB"）。
//
// 单位表到 PB、字节数不带小数、其余保留一位。此前 dv 的 table_printer 与网关的
// json_mapper 各写了一份，单位表还不一样（TB vs PB）——同一个容量在命令行和
// 网页上可能显示成不同的数。
//
// 浏览器端不要再算一遍：后端凡是给了 sizeText 的字段一律直接用，webui 的
// formatBytes 只用于前端自己算出来的字节数（作业进度）。
std::string FormatBytes(unsigned long long bytes);

// Console input utilities
std::string ReadPassword(const std::string& prompt);

// 标准输入是否连着终端。用来区分"能弹确认提示"与"脚本/管道调用"——后者不能阻塞等待
// 输入，只能要求调用方显式给出选择。
bool IsInteractiveStdin();
}  // namespace utils

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_
