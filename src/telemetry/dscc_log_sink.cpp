#include "telemetry/dscc_log_sink.h"

#include <QString>
#include <QVariantMap>

#include "dscc/core/common/logger.h"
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

    // notify.error 一类的记录里，NotificationFields() 已经把 Notification 的
    // code / text / 全部 params 摊平进 fields；整份挂到 extra，code 另外提成
    // tag，这样 Issues 列表可以直接按错误码切片。
    QVariantMap tags;
    if (data.contains(QStringLiteral("code"))) {
      tags.insert(QStringLiteral("dscc_code"), data.value(QStringLiteral("code")));
    }
    CaptureError(QStringLiteral("dscc.core"), message, tags, data);
  });
#endif
}

void RemoveDsccLogSink() {
#ifdef DSCC_HAS_LOGGER_SINK
  dscc::detail::SetLoggerSink({});
#endif
}

}  // namespace telemetry
