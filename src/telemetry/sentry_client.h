#ifndef DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CLIENT_H_

#include <QString>
#include <QStringList>
#include <QVariantMap>

// Sentry 上报门面。dv / dvagentd / dvwebd 三个进程共用，保证同一次故障在三端
// 产生形状一致的事件（与桌面客户端 SentryBridge 对齐）。
//
// 分流约定（这是与被删掉的旧实现最大的差别，旧实现把每次 PrintError 都变成
// Issue，用户敲错命令也占一条）：
//   AddBreadcrumb  常规日志。不产生 Issue，只作为下一次事件的前置上下文。
//   CaptureError   真正的失败。产生 Issue。
//   两者都会额外写一条 Sentry 结构化 Log（debug 级除外，见 EmitLog）。
//
// 未配置 DSN 时全部函数都是 no-op 且不产生任何网络行为，因此开发构建、契约测试
// 无需联网，也无需条件编译。
namespace telemetry {

// DSN 解析优先级：DV_SENTRY_DSN 环境变量 > DV_TEST_SENTRY_DSN 环境变量 >
// 编译期注入的当前环境 profile。两个环境变量都以"是否存在"而非"是否非空"判定，
// 因此显式导出空串即可关闭上报——test/test_all_commands_linux.sh 正是这么用的。
bool IsConfigured();

// app_name 取 "dv" / "dvagentd" / "dvwebd"，决定 Sentry 缓存子目录与 binary tag。
// 返回 false 表示配置了 DSN 但初始化失败；未配置 DSN 时返回 true（无事可做）。
// 不向 stdout 打印任何内容——覆盖测试脚本用正则抓 stdout。
bool Init(const QString& app_name);

// flush 并关闭。必须在 QCoreApplication 析构前调用。
void Shutdown();

void SetUser(const QString& id, const QString& username);
void ClearUser();

void SetTag(const QString& key, const QString& value);
// 注意 sentry_set_context 是整体替换而非合并，调用方须一次给全。
void SetContext(const QString& key, const QVariantMap& data);

void AddBreadcrumb(const QString& category, const QString& level, const QString& message,
                   const QVariantMap& data = QVariantMap());

// fingerprint 非空时固定事件的聚合键。消息文案里插了设备路径、文件名、安全域名
// 与用户名，默认按文案聚合的话，"未找到安全域: A" 与 "未找到安全域: B" 会变成两条
// Issue、两封邮件；按错误码聚合才能把同类故障收敛成一条。
void CaptureError(const QString& logger, const QString& message,
                  const QVariantMap& tags = QVariantMap(), const QVariantMap& extra = QVariantMap(),
                  const QStringList& fingerprint = QStringList());

// 最近一条 error 级 breadcrumb 的文案。命令以非零码结束时作为 Issue 的正文，
// 这样 Issue 标题就是用户真正看到的那句报错，而不是一个干巴巴的退出码。
QString LastErrorMessage();

// 标记本次失败是程序自己出了问题，而不是用户的正常处境。
//
// 这是默认不上报的白名单闸，与旧的 MarkUserInputError 黑名单正好相反。旧做法按
// 退出码反推"是不是故障"，但退出码 1/5/7/8 全是普通用户错误（漏参数、找不到安全域、
// 状态不对），于是 "请提供所属安全域 (-d 或 --domain)" 也占了一条 Issue。
// 凡是走到 output::PrintError 的失败都已经向用户解释清楚了，不需要再告警一次；
// 真正的崩溃由 sentry-native 的 inproc handler 自动捕获，不依赖这个标记。
void MarkInternalError();
bool WasInternalError();

// 写一条 Sentry 结构化 Log。level 取 "debug"/"info"/"warning"/"error"；
// debug 级刻意不写入 Logs（量大、诊断价值低），仅留在 breadcrumb 里。
void EmitLog(const QString& level, const QString& message);

}  // namespace telemetry

#endif  // DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CLIENT_H_
