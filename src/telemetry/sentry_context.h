#ifndef DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CONTEXT_H_
#define DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CONTEXT_H_

#include <QString>

// sentry-native 自己只填 "os" 与 "trace" 两个 context。这里补齐其余部分，让一条
// Issue 不必再回头问用户"你当时在什么机器上、什么环境跑的"。
//
// 桌面客户端的同名实现（SentryBridge::installStartupContexts）只有 Windows /
// macOS 分支，Linux 下全部取空值，所以这里的数据源是重写的：sysinfo(2) 与
// /proc/{stat,cpuinfo,self/status}。无头进程没有屏幕，screen_* 一族不上报。
namespace telemetry {

// 安装 app / device / culture / runtime / cli 五个 context 与启动 tag。
// 由 telemetry::Init() 在 sentry_init() 成功后调用。
void InstallStartupContexts(const QString& app_name, const QString& app_version);

// 重新采集易变字段（进程 RSS 与系统内存），使事件反映故障当时而非启动时的水位。
// sentry_set_context 整体替换，所以这里连同缓存的静态字段一起重发。
void RefreshRuntimeContext();

}  // namespace telemetry

#endif  // DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_SENTRY_CONTEXT_H_
