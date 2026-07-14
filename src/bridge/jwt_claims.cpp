#include "bridge/jwt_claims.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonDocument>
#include <QStringList>

namespace bridge {
namespace {

// 本地时钟允许的偏差：exp 已过但在此窗口内仍视为有效。
constexpr qint64 kClockSkewSecs = 30;

}  // namespace

QJsonObject ParseJwtClaims(const QString& token) {
  const QStringList parts = token.split(QLatin1Char('.'));
  if (parts.size() < 2) {
    return QJsonObject();
  }
  const QByteArray payload = QByteArray::fromBase64(
      parts.at(1).toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
  const QJsonDocument doc = QJsonDocument::fromJson(payload);
  return doc.isObject() ? doc.object() : QJsonObject();
}

bool IsJwtExpired(const QString& token) {
  const QJsonObject claims = ParseJwtClaims(token);
  const qint64 exp = static_cast<qint64>(claims.value(QStringLiteral("exp")).toDouble(0));
  if (exp <= 0) {
    return false;
  }
  return QDateTime::currentSecsSinceEpoch() > exp + kClockSkewSecs;
}

}  // namespace bridge
