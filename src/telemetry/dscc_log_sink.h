#ifndef DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_DSCC_LOG_SINK_H_
#define DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_DSCC_LOG_SINK_H_

// 把 CoreLib 的日志接进 Sentry。只有 dvagentd 用得上——logger.cpp 属于
// libdscc_core，而 dv / dvwebd 都不链接它（业务全在守护进程里跑）。
//
// 这是本项目能拿到 CoreLib 完整错误语义的唯一入口：dv 侧经 gRPC 传回来的只剩
// 压扁后的 OpResult{ok, error, code∈0..7}，Notification 的原始 code 与 params
// 到那一步已经丢了。
//
// 与桌面客户端的一处关键差异：它在 sink 里跳过 notify.* 记录（因为 DsccBridge
// 已从 Qt 信号侧单独上报过一遍，转发会重复）；本项目不跳过，正因为这里是唯一
// 入口，跳过就等于什么都拿不到。
namespace telemetry {

// 挂载 sink。DSCC SDK 太旧（没有 DSCC_HAS_LOGGER_SINK）时为 no-op。
void InstallDsccLogSink();

// 摘除 sink。必须早于 telemetry::Shutdown()，因为 CoreLib 关停过程本身还会打日志。
void RemoveDsccLogSink();

}  // namespace telemetry

#endif  // DATASAFEBOX_CMD_CLI_SRC_TELEMETRY_DSCC_LOG_SINK_H_
