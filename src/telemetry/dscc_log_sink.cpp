#include "telemetry/dscc_log_sink.h"

#include <QString>
#include <QStringList>
#include <QVariantMap>

#include "dscc/core/common/logger.h"
#include "telemetry/dscc_error_policy.h"
#include "telemetry/sentry_client.h"

namespace telemetry {

#ifdef DSCC_HAS_LOGGER_SINK
namespace {

QString LevelName(dscc::detail::LogSeverity severity) {
  switch (severity) {
    case dscc::detail::LogSeverity::kDebug:
      return QStringLiteral("debug");
    case dscc::detail::LogSeverity::kInfo:
      return QStringLiteral("info");
    case dscc::detail::LogSeverity::kWarning:
      return QStringLiteral("warning");
    case dscc::detail::LogSeverity::kError:
      return QStringLiteral("error");
  }
  return QStringLiteral("info");
}

QVariantMap ToVariantMap(const dscc::detail::LogFieldList& fields) {
  QVariantMap map;
  for (const auto& field : fields) {
    map.insert(field.first, field.second);
  }
  return map;
}

}  // namespace
#endif  // DSCC_HAS_LOGGER_SINK

void InstallDsccLogSink() {
#ifdef DSCC_HAS_LOGGER_SINK
  dscc::detail::SetLoggerSink([](dscc::detail::LogSeverity severity, const QString& message,
                                 const dscc::detail::LogFieldList& fields) {
    const QString level = LevelName(severity);
    const QVariantMap data = ToVariantMap(fields);

    if (severity != dscc::detail::LogSeverity::kError) {
      AddBreadcrumb(QStringLiteral("dscc.core"), level, message, data);
      return;
    }

    // 分级闸：只有内部故障才配得上一条 Issue。用户前置条件（盘没插、已挂载、
    // 有 LUKS 签名）、网络抖动、查不到记录，一律退回 breadcrumb——仍然写 Sentry
    // Log、仍然更新 LastErrorMessage()，只是不再产生 Issue，也就不再发邮件。
    // 这一步之前，后台同步每 10 秒重报一次"实例的盘不在本机"，单条 Issue 攒到
    // 1472 个事件，占了整个 project 的 77%。
    int code = 0;
    const bool has_code = ExtractNotificationCode(fields, &code);
    if (has_code && !IsInternalDsccCode(code)) {
      AddBreadcrumb(QStringLiteral("dscc.core"), level, message, data);
      return;
    }
    // 取不到通知码的只有 CoreLib 自己那十几处 LogError（DomainDb 建表/迁移、
    // 凭据解析、wrapped key、meta db），全是内部不变量被破坏，照报不误。
    // 业务侧的失败一律走 LogNotification / LogOperationFailure，必带通知码。

    // notify.error 一类的记录里，NotificationFields() 已经把 Notification 的
    // code / text / 全部 params 摊平进 fields；整份挂到 extra，code 另外提成
    // tag，这样 Issues 列表可以直接按错误码切片。
    QVariantMap tags;
    if (has_code) {
      tags.insert(QStringLiteral("dscc_code"), code);
    }
    // fingerprint 按错误码而非格式化文案聚合：消息里插了设备路径与文件名，
    // 不固定 fingerprint 的话每换一个路径就裂变出一条新 Issue、多发一封邮件。
    // 无码的那十几条文案是固定字面量，不含插值，直接用 message 做键即可。
    CaptureError(
        QStringLiteral("dscc.core"), message, tags, data,
        QStringList{QStringLiteral("dscc.core"), has_code ? QString::number(code) : message});
  });
#endif
}

void RemoveDsccLogSink() {
#ifdef DSCC_HAS_LOGGER_SINK
  dscc::detail::SetLoggerSink({});
#endif
}

}  // namespace telemetry
