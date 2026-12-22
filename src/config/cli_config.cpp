#include "config/cli_config.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>

#include "bridge/app_paths.h"

// 编译期由 CMake 注入两套环境的端点宏。未注入时退化为空串，便于纯编译验证。
#ifndef PROD_DOMAIN_MGR_SERVICE_URL
#define PROD_DOMAIN_MGR_SERVICE_URL ""
#endif
#ifndef PROD_DIANSHU_SSO_SERVICE_URL
#define PROD_DIANSHU_SSO_SERVICE_URL ""
#endif
#ifndef PROD_OPENBAO_SERVICE_URL
#define PROD_OPENBAO_SERVICE_URL ""
#endif
#ifndef PROD_CASDOOR_CLIENT_ID
#define PROD_CASDOOR_CLIENT_ID ""
#endif
#ifndef PROD_CASDOOR_REDIRECT_URI
#define PROD_CASDOOR_REDIRECT_URI ""
#endif
#ifndef PROD_CASDOOR_STATE_URL
#define PROD_CASDOOR_STATE_URL ""
#endif
#ifndef PROD_TRANSFER_SIGNAL_URL
#define PROD_TRANSFER_SIGNAL_URL ""
#endif
#ifndef PROD_SOKETI_WS_URL
#define PROD_SOKETI_WS_URL ""
#endif
#ifndef PROD_SOKETI_APP_KEY
#define PROD_SOKETI_APP_KEY ""
#endif
#ifndef PROD_SENTRY_DSN
#define PROD_SENTRY_DSN ""
#endif

#ifndef TEST_DOMAIN_MGR_SERVICE_URL
#define TEST_DOMAIN_MGR_SERVICE_URL ""
#endif
#ifndef TEST_DIANSHU_SSO_SERVICE_URL
#define TEST_DIANSHU_SSO_SERVICE_URL ""
#endif
#ifndef TEST_OPENBAO_SERVICE_URL
#define TEST_OPENBAO_SERVICE_URL ""
#endif
#ifndef TEST_CASDOOR_CLIENT_ID
#define TEST_CASDOOR_CLIENT_ID ""
#endif
#ifndef TEST_CASDOOR_REDIRECT_URI
#define TEST_CASDOOR_REDIRECT_URI ""
#endif
#ifndef TEST_CASDOOR_STATE_URL
#define TEST_CASDOOR_STATE_URL ""
#endif
#ifndef TEST_TRANSFER_SIGNAL_URL
#define TEST_TRANSFER_SIGNAL_URL ""
#endif
#ifndef TEST_SOKETI_WS_URL
#define TEST_SOKETI_WS_URL ""
#endif
#ifndef TEST_SOKETI_APP_KEY
#define TEST_SOKETI_APP_KEY ""
#endif
#ifndef TEST_SENTRY_DSN
#define TEST_SENTRY_DSN ""
#endif

namespace cli_config {
namespace {

constexpr ServerProfile kProd{
    "prod",
    PROD_DOMAIN_MGR_SERVICE_URL,
    PROD_DIANSHU_SSO_SERVICE_URL,
    PROD_OPENBAO_SERVICE_URL,
    PROD_CASDOOR_CLIENT_ID,
    PROD_CASDOOR_REDIRECT_URI,
    PROD_CASDOOR_STATE_URL,
    PROD_TRANSFER_SIGNAL_URL,
    PROD_SOKETI_WS_URL,
    PROD_SOKETI_APP_KEY,
    PROD_SENTRY_DSN,
};

constexpr ServerProfile kTest{
    "test",
    TEST_DOMAIN_MGR_SERVICE_URL,
    TEST_DIANSHU_SSO_SERVICE_URL,
    TEST_OPENBAO_SERVICE_URL,
    TEST_CASDOOR_CLIENT_ID,
    TEST_CASDOOR_REDIRECT_URI,
    TEST_CASDOOR_STATE_URL,
    TEST_TRANSFER_SIGNAL_URL,
    TEST_SOKETI_WS_URL,
    TEST_SOKETI_APP_KEY,
    TEST_SENTRY_DSN,
};

// 本次进程的 --env 覆盖（命令解析层在分发前设置）。
QString& OverrideRef() {
  static QString value;
  return value;
}

QString Normalize(const QString& env) { return env.trimmed().toLower(); }

constexpr char kEnvSettingsKey[] = "core/env";

}  // namespace

bool IsValidEnvId(const QString& env) {
  const QString normalized = Normalize(env);
  return normalized == QLatin1String(kProd.id) || normalized == QLatin1String(kTest.id);
}

void SetEnvOverride(const QString& env) {
  const QString normalized = Normalize(env);
  OverrideRef() = IsValidEnvId(normalized) ? normalized : QString();
}

QString PersistedEnvId() {
  const QSettings settings(app_paths::ConfigFilePath(), QSettings::IniFormat);
  const QString value = Normalize(settings.value(QLatin1String(kEnvSettingsKey)).toString());
  return IsValidEnvId(value) ? value : QString();
}

bool SetPersistedEnvId(const QString& env, QString* error) {
  const QString normalized = Normalize(env);
  if (!IsValidEnvId(normalized)) {
    if (error != nullptr) {
      *error = QStringLiteral("无效的环境: %1（可选 test 或 prod）").arg(env);
    }
    return false;
  }

  const QString config_path = app_paths::ConfigFilePath();
  QDir().mkpath(QFileInfo(config_path).absolutePath());

  QSettings settings(config_path, QSettings::IniFormat);
  settings.setValue(QLatin1String(kEnvSettingsKey), normalized);
  settings.sync();
  if (settings.status() != QSettings::NoError) {
    if (error != nullptr) {
      *error = QStringLiteral("无法写入配置文件: %1").arg(config_path);
    }
    return false;
  }
  return true;
}

QString CurrentEnvId() {
  const QString& override_env = OverrideRef();
  if (IsValidEnvId(override_env)) {
    return override_env;
  }
  const QString from_env = Normalize(qEnvironmentVariable("DV_ENV"));
  if (IsValidEnvId(from_env)) {
    return from_env;
  }
  const QString persisted = PersistedEnvId();
  if (IsValidEnvId(persisted)) {
    return persisted;
  }
  return QLatin1String(kProd.id);
}

const ServerProfile& ProfileFor(const QString& env) {
  return Normalize(env) == QLatin1String(kTest.id) ? kTest : kProd;
}

const ServerProfile& CurrentProfile() { return ProfileFor(CurrentEnvId()); }

}  // namespace cli_config
