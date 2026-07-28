#ifndef DATASAFEBOX_CMD_CLI_SRC_UTILS_EXPIRE_DATE_H_
#define DATASAFEBOX_CMD_CLI_SRC_UTILS_EXPIRE_DATE_H_

#include <cstdint>
#include <string>

// 授权截止日期的解析与展示。独立成一个不依赖终端的编译单元，好让 dv 与 dvwebd
// 共用同一套日期语义——"2026-07-30 是否包含当天"这类问题一旦在两个入口分叉，
// 用户在网页上申请到的期限就会和命令行不一样。
namespace utils {

// 把用户填写的授权截止日期解析成绝对时刻（epoch 毫秒），空串表示永久（*out_ms = 0）。
// 接受 "2026-07-30" 与 "2026/07/30" 两种写法，按本地时区取当日 23:59:59——需求是
// "该日期当天有效"，秒级精度与后端 DATETIME 列一致。失败时 *out_ms 归零。
//
// 刻意不复用 SDK 的 dscc::ParseDateTimeString：它对不带时区的输入强制按 UTC 解释，
// 对 GMT+8 的使用者会把截止时刻整体前移 8 小时。
//
// 用本地时区只影响"如何理解用户敲下的这一天"，不参与"是否已过期"的判定——后者一律
// 由后端 expireTime 与同一响应里的 serverTime 裁决（见 dscc/core/daemon/whitelist_ttl.h）。
bool ParseExpireDateToMs(const std::string& raw, int64_t* out_ms, std::string* error = nullptr);

// 截止时刻（epoch 毫秒）的中文展示，<= 0 显示为"永久"。
std::string FormatExpireDate(int64_t expire_date_ms);

// 今天往后 days 天的 23:59:59（epoch 毫秒），用作未指定截止日期时的默认值。
int64_t ExpireDateFromToday(int days);

}  // namespace utils

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_EXPIRE_DATE_H_
