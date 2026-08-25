#include "bridge/app_paths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QStandardPaths>

#include "config/cli_config.h"

namespace app_paths {

QString BaseDir() {
  const QByteArray override_dir = qgetenv("DV_DATA_DIR");
  if (!override_dir.isEmpty()) {
    return QDir::cleanPath(QString::fromLocal8Bit(override_dir));
  }
  const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  return QDir(base).filePath(QStringLiteral("dv"));
}

QString DataRoot() { return QDir(BaseDir()).filePath(cli_config::CurrentEnvId()); }

QString ConfigFilePath() { return QDir(BaseDir()).filePath(QStringLiteral("config.ini")); }

QString MetaDbPath() { return QDir(DataRoot()).filePath(QStringLiteral("meta.db")); }

QString SessionFilePath() { return QDir(DataRoot()).filePath(QStringLiteral("session.json")); }

QString CoreLogPath() { return QDir(DataRoot()).filePath(QStringLiteral("logs/dscc-core.log")); }

QString SentryDbPath(const QString& app_name) {
  return QDir(DataRoot()).filePath(QStringLiteral("sentry/%1").arg(app_name));
}

QString UserDomainDbPath(const QString& user_id) {
  const QByteArray digest =
      QCryptographicHash::hash(user_id.toUtf8(), QCryptographicHash::Sha256).toHex();
  return QDir(DataRoot())
      .filePath(QStringLiteral("users/%1/domain.db").arg(QString::fromLatin1(digest)));
}

bool EnsureDataRoot(QString* error) {
  const QString root = DataRoot();
  if (!QDir().mkpath(root) || !QDir().mkpath(QDir(root).filePath(QStringLiteral("logs")))) {
    if (error) {
      *error = QStringLiteral("无法创建数据目录: %1").arg(root);
    }
    return false;
  }
  return true;
}

}  // namespace app_paths
