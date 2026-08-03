#include "bridge/session_store.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include "bridge/app_paths.h"

namespace bridge {
namespace session_store {

std::optional<Session> Load() {
  QFile file(app_paths::SessionFilePath());
  if (!file.open(QIODevice::ReadOnly)) {
    return std::nullopt;
  }

  QJsonParseError parse_error{};
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parse_error);
  if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
    return std::nullopt;
  }

  const QJsonObject obj = doc.object();
  Session session;
  session.user_id = obj.value(QStringLiteral("userId")).toString();
  session.user_name = obj.value(QStringLiteral("userName")).toString();
  session.display_name = obj.value(QStringLiteral("displayName")).toString();
  session.avatar = obj.value(QStringLiteral("avatar")).toString();
  session.owner = obj.value(QStringLiteral("owner")).toString();
  session.access_token = obj.value(QStringLiteral("accessToken")).toString();
  session.refresh_token = obj.value(QStringLiteral("refreshToken")).toString();
  session.server_url = obj.value(QStringLiteral("serverUrl")).toString();
  session.login_time = obj.value(QStringLiteral("loginTime")).toString();
  if (!session.IsValid()) {
    return std::nullopt;
  }
  return session;
}

bool Save(const Session& session, QString* error) {
  QString path_error;
  if (!app_paths::EnsureDataRoot(&path_error)) {
    if (error) {
      *error = path_error;
    }
    return false;
  }

  QJsonObject obj;
  obj.insert(QStringLiteral("userId"), session.user_id);
  obj.insert(QStringLiteral("userName"), session.user_name);
  obj.insert(QStringLiteral("displayName"), session.display_name);
  obj.insert(QStringLiteral("avatar"), session.avatar);
  obj.insert(QStringLiteral("owner"), session.owner);
  obj.insert(QStringLiteral("accessToken"), session.access_token);
  obj.insert(QStringLiteral("refreshToken"), session.refresh_token);
  obj.insert(QStringLiteral("serverUrl"), session.server_url);
  obj.insert(QStringLiteral("loginTime"), session.login_time);

  QFile file(app_paths::SessionFilePath());
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) {
      *error = QStringLiteral("无法写入会话文件: %1").arg(file.fileName());
    }
    return false;
  }
  // 会话文件包含访问令牌，仅允许属主读写。
  file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
  file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
  file.close();
  return true;
}

bool Clear() {
  QFile file(app_paths::SessionFilePath());
  if (!file.exists()) {
    return true;
  }
  return file.remove();
}

}  // namespace session_store
}  // namespace bridge
