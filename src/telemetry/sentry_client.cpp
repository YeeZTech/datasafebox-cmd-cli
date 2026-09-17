#include "telemetry/sentry_client.h"

#include <QDir>
#include <QMetaType>
#include <QMutex>
#include <QMutexLocker>
#include <QStringList>
#include <QSysInfo>
#include <QVariant>
#include <cstdint>

#include <sentry.h>

#include "bridge/app_paths.h"
#include "config/cli_config.h"
#include "telemetry/sentry_context.h"

#ifndef DV_VERSION
#define DV_VERSION "unknown"
#endif

namespace telemetry {
namespace {

// dv 是一次性进程：命令跑完就退出，不能因为 Sentry 还在重试上报而卡住用户的终端。
constexpr uint64_t kShutdownFlushTimeoutMs = 2000;
constexpr size_t kMaxBreadcrumbs = 100;

bool g_initialized = false;
QString g_app_name;

// LastErrorMessage 会被守护进程的多个线程读写（CoreLib 日志 sink 不保证在 Qt
// 线程上回调），单独用一把锁保护，不与 sentry-native 自己的锁纠缠。
QMutex g_last_error_mutex;
QString g_last_error;

// 只有 dv 的单线程命令路径会写它（命令层显式标记内部故障），无需加锁。
bool g_internal_error = false;

// 上报路径自身若再触发上报就会无限递归（CaptureError -> PrintError -> breadcrumb）。
// 按线程抑制，而不是全局，否则守护进程里一个线程上报就会静默丢掉另一个线程的记录。
thread_local bool t_in_report = false;

struct ReportGuard {
  ReportGuard() { t_in_report = true; }
  ~ReportGuard() { t_in_report = false; }
};

sentry_value_t ToSentryValue(const QVariant& value) {
  // Qt5 没有 QVariant::typeId()，用 type() 转成 QMetaType::Type 后再分支，
  // 这样在 Qt5/Qt6 下是同一份代码。
  switch (static_cast<QMetaType::Type>(value.type())) {
    case QMetaType::Bool:
      return sentry_value_new_bool(value.toBool() ? 1 : 0);
    case QMetaType::Double:
    case QMetaType::Float:
      return sentry_value_new_double(value.toDouble());
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong: {
      // 数值必须以数值形态上报，否则 Sentry 不会把 device.memory_size 渲染成
      // "15.4 GiB" 而是原样显示字符串。字节数会溢出 int32，退回 double——
      // double 能精确表示到 2^53，远超这里出现的任何值。
      const qlonglong as_int = value.toLongLong();
      if (as_int >= INT32_MIN && as_int <= INT32_MAX) {
        return sentry_value_new_int32(static_cast<int32_t>(as_int));
      }
      return sentry_value_new_double(static_cast<double>(as_int));
    }
    default:
      return sentry_value_new_string(value.toString().toUtf8().constData());
  }
}

sentry_value_t ToSentryObject(const QVariantMap& map) {
  sentry_value_t object = sentry_value_new_object();
  for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
    sentry_value_set_by_key(object, it.key().toUtf8().constData(), ToSentryValue(it.value()));
  }
  return object;
}

// Sentry 的 tag 永远是字符串，与 extra 不同，不能保留数值类型。
sentry_value_t ToSentryTags(const QVariantMap& map) {
  sentry_value_t object = sentry_value_new_object();
  for (auto it = map.constBegin(); it != map.constEnd(); ++it) {
    sentry_value_set_by_key(object, it.key().toUtf8().constData(),
                            sentry_value_new_string(it.value().toString().toUtf8().constData()));
  }
  return object;
}

QString ResolveDsn() {
  // "是否存在"而非"是否非空"：导出空串是明确的关闭意图（覆盖测试脚本用
  // export DV_TEST_SENTRY_DSN="${DV_TEST_SENTRY_DSN-}" 无条件导出）。
  if (qEnvironmentVariableIsSet("DV_SENTRY_DSN")) {
    return QString::fromLocal8Bit(qgetenv("DV_SENTRY_DSN"));
  }
  if (qEnvironmentVariableIsSet("DV_TEST_SENTRY_DSN")) {
    return QString::fromLocal8Bit(qgetenv("DV_TEST_SENTRY_DSN"));
  }
  const char* profile_dsn = cli_config::CurrentProfile().sentry_dsn;
  return profile_dsn ? QString::fromUtf8(profile_dsn) : QString();
}

// CLI 的环境 id 是 prod/test，Sentry 侧沿用桌面客户端已有的 production/test
// 两个 environment，因此 prod 要映射一次。
QString ResolveEnvironment() {
  return cli_config::CurrentEnvId() == QLatin1String("test") ? QStringLiteral("test")
                                                             : QStringLiteral("production");
}

// 与 project 21 里已有的 dv@1.0.1 release 保持同一命名，历史事件不至于断档。
QString ResolveRelease() { return QStringLiteral("dv@") + QLatin1String(DV_VERSION); }

}  // namespace

bool IsConfigured() { return !ResolveDsn().isEmpty(); }

bool Init(const QString& app_name) {
  if (g_initialized) {
    return true;
  }
  const QString dsn = ResolveDsn();
  if (dsn.isEmpty()) {
    return true;  // 未配置即完全关闭，不是错误。
  }

  const QString db_path = app_paths::SentryDbPath(app_name);
  if (!QDir().mkpath(db_path)) {
    // 上报是尽力而为的辅助能力，建不了缓存目录也不该让命令失败。
    return false;
  }

  sentry_options_t* options = sentry_options_new();
  sentry_options_set_dsn(options, dsn.toUtf8().constData());
  sentry_options_set_release(options, ResolveRelease().toUtf8().constData());
  sentry_options_set_environment(options, ResolveEnvironment().toUtf8().constData());
  // 同一个 release 会同时构建 x64 与 arm64 两种包，dist 区分开便于排查只在某个
  // 架构上出现的问题。
  sentry_options_set_dist(options, QSysInfo::currentCpuArchitecture().toUtf8().constData());
  sentry_options_set_database_path(options, db_path.toUtf8().constData());
  sentry_options_set_max_breadcrumbs(options, kMaxBreadcrumbs);
  sentry_options_set_shutdown_timeout(options, kShutdownFlushTimeoutMs);
  // 结构化 Logs：独立于 breadcrumb/Issue 的一条常开流，在 Sentry 的 Logs
  // 浏览器里可查，且与事件按 trace 关联。
  sentry_options_set_enable_logs(options, 1);
  // sentry-native 的诊断输出走 stderr，不会污染被覆盖测试脚本正则解析的 stdout。
  if (qEnvironmentVariableIsSet("DV_SENTRY_DEBUG")) {
    sentry_options_set_debug(options, 1);
  }

  if (sentry_init(options) != 0) {
    return false;
  }

  g_initialized = true;
  g_app_name = app_name;
  InstallStartupContexts(app_name, QString::fromLatin1(DV_VERSION));
  return true;
}

void Shutdown() {
  if (!g_initialized) {
    return;
  }
  g_initialized = false;
  sentry_flush(kShutdownFlushTimeoutMs);
  sentry_close();
}

void SetUser(const QString& id, const QString& username) {
  if (!g_initialized || id.isEmpty()) {
    return;
  }
  sentry_value_t user = sentry_value_new_object();
  sentry_value_set_by_key(user, "id", sentry_value_new_string(id.toUtf8().constData()));
  if (!username.isEmpty()) {
    sentry_value_set_by_key(user, "username",
                            sentry_value_new_string(username.toUtf8().constData()));
  }
  // 邮箱刻意不上报：定位到人有 id + username 已经够用，多带一项就是多一项 PII。
  sentry_set_user(user);
}

void ClearUser() {
  if (!g_initialized) {
    return;
  }
  sentry_remove_user();
}

void SetTag(const QString& key, const QString& value) {
  if (!g_initialized) {
    return;
  }
  sentry_set_tag(key.toUtf8().constData(), value.toUtf8().constData());
}

void SetContext(const QString& key, const QVariantMap& data) {
  if (!g_initialized) {
    return;
  }
  sentry_set_context(key.toUtf8().constData(), ToSentryObject(data));
}

void AddBreadcrumb(const QString& category, const QString& level, const QString& message,
                   const QVariantMap& data) {
  if (level == QLatin1String("error")) {
    // 即使未初始化也要记住：命令可能在 Sentry 起来之前就失败了。
    QMutexLocker lock(&g_last_error_mutex);
    g_last_error = message;
  }
  if (!g_initialized || t_in_report || message.isEmpty()) {
    return;
  }
  ReportGuard guard;

  sentry_value_t crumb = sentry_value_new_breadcrumb("default", message.toUtf8().constData());
  sentry_value_set_by_key(crumb, "category",
                          sentry_value_new_string(category.toUtf8().constData()));
  sentry_value_set_by_key(crumb, "level", sentry_value_new_string(level.toUtf8().constData()));
  if (!data.isEmpty()) {
    sentry_value_set_by_key(crumb, "data", ToSentryObject(data));
  }
  sentry_add_breadcrumb(crumb);

  EmitLog(level, QStringLiteral("[%1] %2").arg(category, message));
}

void CaptureError(const QString& logger, const QString& message, const QVariantMap& tags,
                  const QVariantMap& extra, const QStringList& fingerprint) {
  {
    QMutexLocker lock(&g_last_error_mutex);
    g_last_error = message;
  }
  if (!g_initialized || t_in_report || message.isEmpty()) {
    return;
  }
  ReportGuard guard;

  // 事件发出前刷新内存水位，让 Issue 反映故障当时的进程footprint。
  RefreshRuntimeContext();

  sentry_value_t event = sentry_value_new_event();
  sentry_value_set_by_key(event, "level", sentry_value_new_string("error"));
  sentry_value_set_by_key(event, "logger", sentry_value_new_string(logger.toUtf8().constData()));

  sentry_value_t message_object = sentry_value_new_object();
  sentry_value_set_by_key(message_object, "formatted",
                          sentry_value_new_string(message.toUtf8().constData()));
  sentry_value_set_by_key(event, "message", message_object);

  if (!tags.isEmpty()) {
    sentry_value_set_by_key(event, "tags", ToSentryTags(tags));
  }
  if (!extra.isEmpty()) {
    sentry_value_set_by_key(event, "extra", ToSentryObject(extra));
  }
  if (!fingerprint.isEmpty()) {
    sentry_value_t parts = sentry_value_new_list();
    for (const QString& part : fingerprint) {
      sentry_value_append(parts, sentry_value_new_string(part.toUtf8().constData()));
    }
    sentry_value_set_by_key(event, "fingerprint", parts);
  }

  sentry_capture_event(event);
  EmitLog(QStringLiteral("error"), QStringLiteral("[%1] %2").arg(logger, message));
}

QString LastErrorMessage() {
  QMutexLocker lock(&g_last_error_mutex);
  return g_last_error;
}

void MarkInternalError() { g_internal_error = true; }

bool WasInternalError() { return g_internal_error; }

void EmitLog(const QString& level, const QString& message) {
  if (!g_initialized) {
    return;
  }
  // debug 级不进 Logs：CoreLib 的 debug 记录量很大，全量转发会淹没日志摄取，
  // 而它在真正出事的那条事件上已经以 breadcrumb 形式保留了。
  if (level == QLatin1String("debug")) {
    return;
  }
  const QByteArray utf8 = message.toUtf8();
  if (level == QLatin1String("error")) {
    sentry_log_error("%s", utf8.constData());
  } else if (level == QLatin1String("warning")) {
    sentry_log_warn("%s", utf8.constData());
  } else {
    sentry_log_info("%s", utf8.constData());
  }
}

}  // namespace telemetry
