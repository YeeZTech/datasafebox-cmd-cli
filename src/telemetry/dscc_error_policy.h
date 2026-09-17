#ifndef DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_DSCC_ERROR_POLICY_H_
#define DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_DSCC_ERROR_POLICY_H_

// CoreLib 错误码的上报分级。只有 dvagentd 用得上——分级的唯一消费者是
// dscc_log_sink，而 dv / dvwebd 都不链接 libdscc_core。
//
// 存在的理由：sink 曾把 CoreLib 的每一条 kError 都变成 Issue，于是"实例的盘没插在
// 本机"这种纯环境问题，被后台同步定时器每 10 秒重报一次，单条 Issue 攒到 1472 个
// 事件，占了整个 project 的 77%。用户敲错参数、找不到安全域同理——那些都是命令行
// 侧已经处理并向用户解释清楚的正常处境，不该占一条 Issue、发一封邮件。
//
// 判据（与 main.cpp 的 ShouldReport 同源）：Issue 只留给"程序自己出了问题"，即
// 本地 DB 读写失败、加密引擎异常、trammel 内核模块异常、后端返回违反契约、宿主机
// 缺少我们依赖的命令行工具。用户可以自己看懂并处理的失败一律降级为 breadcrumb +
// Sentry 结构化 Log——仍然可检索，只是不再产生 Issue。
#include "dscc/core/common/logger.h"

namespace telemetry {

// code 取 dscc::Notification::NotificationCode 的整数值（sink 从日志 fields 里的
// "code" 字段拿到）。返回 true 表示值得变成 Issue。
//
// 刻意采用白名单 + default 返回 false：CoreLib 今后新增的通知码默认走 Logs，
// 不会在谁都没注意的情况下把告警噪音重新加回来。
bool IsInternalDsccCode(int code);

// 从有序的日志 fields 里取出通知码，取到写入 *out 并返回 true。
//
// 必须按顺序扫原始 fields，不能先摊平成 QVariantMap：map 用 insert 覆盖同名键，
// 而有些通知的 params 里恰好也带一个叫 "code" 的字段——domain_db 的 traceError
// 传 WCDB 错误码名（字符串 "Error"），luks_volume 传 errno（整数 -EINVAL）。
// 它们会把 NotificationFields 先写进去的通知码顶掉；线上 "DomainDb error." 那条
// Issue 的 dscc_code 显示成 "Error" 而不是数字，就是这么来的。
//
// NotificationFields 与 LogOperationFailure 都在 params 之前写入"整型"的通知码，
// 且没有任何 LogOperationFailure 的 ctx 用 "code" 作键，因此"第一个整型的 code"
// 一定是通知码。
//
// 返回 false 表示这条记录没带通知码——只有 CoreLib 自己那十几处 LogError 会这样
// （DomainDb 建表/迁移、凭据解析、wrapped key、meta db），调用方应按内部故障处理。
bool ExtractNotificationCode(const dscc::detail::LogFieldList& fields, int* out);

}  // namespace telemetry

#endif  // DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_DSCC_ERROR_POLICY_H_
