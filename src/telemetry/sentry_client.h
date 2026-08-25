#ifndef DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CLIENT_H_

#include <QString>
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

void CaptureError(const QString& logger, const QString& message,
                  const QVariantMap& tags = QVariantMap(),
                  const QVariantMap& extra = QVariantMap());

// 最近一条 error 级 breadcrumb 的文案。命令以非零码结束时作为 Issue 的正文，
// 这样 Issue 标题就是用户真正看到的那句报错，而不是一个干巴巴的退出码。
QString LastErrorMessage();

// 标记本次失败源于用户输入本身（敲错命令组或子命令），而不是命令没能完成。
// 不能只看退出码：未知子命令返回 2，而未知命令组返回的是通用错误码 1，与真实
// 故障撞在一起。显式标记才不会把 `dv whoam` 这类打字错误又送回 Issues 列表。
void MarkUserInputError();
bool WasUserInputError();

// 写一条 Sentry 结构化 Log。level 取 "debug"/"info"/"warning"/"error"；
// debug 级刻意不写入 Logs（量大、诊断价值低），仅留在 breadcrumb 里。
void EmitLog(const QString& level, const QString& message);

}  // namespace telemetry

#endif  // DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CLIENT_H_
