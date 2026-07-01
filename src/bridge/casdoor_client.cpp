#include "bridge/casdoor_client.h"

#include <QByteArray>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace bridge {
namespace {

constexpr int kHttpTimeoutMs = 15 * 1000;
constexpr qint64 kMaxResponseBytes = 10 * 1024 * 1024;

QString TrimTrailingSlashes(QString value) {
  while (value.endsWith(QLatin1Char('/'))) {
    value.chop(1);
  }
  return value;
}

// 解析 token 里的 JWT payload（base64url），失败返回空对象。与桌面端
// CasdoorHelper::parseJwtClaims 保持一致。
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

struct HttpGetResult {
  int http_code = 0;
  QByteArray body;
  bool timed_out = false;
  bool network_error = false;
  QString error_text;
};

// 同步 GET，带 Bearer 头与 accept:application/json，超时后中止请求。
HttpGetResult DoGet(const QUrl& url, const QString& token) {
  HttpGetResult result;

  QNetworkAccessManager manager;
  QNetworkRequest request(url);
  request.setRawHeader("accept", "application/json");
  if (!token.isEmpty()) {
    request.setRawHeader("Authorization", ("Bearer " + token).toUtf8());
  }

  QNetworkReply* reply = manager.get(request);

  QEventLoop loop;
  QTimer timer;
  timer.setSingleShot(true);
  QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
    reply->abort();
    loop.quit();
  });
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  timer.start(kHttpTimeoutMs);
  if (!reply->isFinished()) {
    loop.exec();
  }

  result.http_code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const QByteArray body = reply->readAll();
  if (body.size() <= kMaxResponseBytes) {
    result.body = body;
  }
  const QNetworkReply::NetworkError net_error = reply->error();
  result.error_text = reply->errorString();
  reply->deleteLater();

  if (net_error == QNetworkReply::OperationCanceledError) {
    result.timed_out = true;
  } else if (net_error != QNetworkReply::NoError) {
    result.network_error = true;
  }
  return result;
}

}  // namespace

CasdoorClient::CasdoorClient(const QString& casdoor_base_url)
    : base_url_(TrimTrailingSlashes(casdoor_base_url.trimmed())) {}

CasdoorClient::AccountResult CasdoorClient::ResolveAccount(const QString& token) const {
  AccountResult result;
  if (token.trimmed().isEmpty()) {
    result.error = QStringLiteral("token 为空，无法解析用户信息");
    return result;
  }

  // 1) 优先从 token 内的 JWT claims 解析，避免额外网络请求（桌面端主路径）。
  const QJsonObject claims = ParseJwtClaims(token);

  QString user_name = claims.value(QStringLiteral("name")).toString().trimmed();
  if (user_name.isEmpty()) {
    QString sub = claims.value(QStringLiteral("sub")).toString().trimmed();
    if (sub.contains(QLatin1Char('/'))) {
      sub = sub.section(QLatin1Char('/'), 1);
    }
    user_name = sub;
  }
  QString auth_user_id = claims.value(QStringLiteral("id")).toString().trimmed();
  if (auth_user_id.isEmpty()) {
    QString sub = claims.value(QStringLiteral("sub")).toString().trimmed();
    if (sub.contains(QLatin1Char('/'))) {
      sub = sub.section(QLatin1Char('/'), 1);
    }
    auth_user_id = sub;
  }
  const QString owner = claims.value(QStringLiteral("owner")).toString().trimmed();

  if (!user_name.isEmpty() && !auth_user_id.isEmpty() && !owner.isEmpty()) {
    result.ok = true;
    result.auth_user_id = auth_user_id;
    result.auth_user_name = user_name;
    result.owner = owner;
    result.display_name = claims.value(QStringLiteral("displayName")).toString().trimmed();
    result.phone = claims.value(QStringLiteral("phone")).toString().trimmed();
    result.email = claims.value(QStringLiteral("email")).toString().trimmed();
    return result;
  }

  // 2) JWT 不完整，回退 casdoor /api/get-account。
  return FetchAccount(token);
}

CasdoorClient::AccountResult CasdoorClient::FetchAccount(const QString& token) const {
  AccountResult result;
  if (!Enabled()) {
    result.error = QStringLiteral("Casdoor 服务未配置");
    return result;
  }

  QUrl url(base_url_ + QStringLiteral("/api/get-account"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("access_token"), token);
  url.setQuery(query);

  const HttpGetResult resp = DoGet(url, token);
  if (resp.timed_out) {
    result.error = QStringLiteral("请求超时: /api/get-account");
    return result;
  }
  if (resp.network_error) {
    result.error = resp.error_text.isEmpty() ? QStringLiteral("网络请求失败: /api/get-account")
                                             : resp.error_text;
    return result;
  }

  const QJsonDocument doc = QJsonDocument::fromJson(resp.body);
  if (!doc.isObject()) {
    result.error = QStringLiteral("解析用户信息失败");
    return result;
  }
  const QJsonObject root = doc.object();
  if (root.value(QStringLiteral("status")).toString().toLower() != QStringLiteral("ok") ||
      !root.value(QStringLiteral("data")).isObject()) {
    const QString msg = root.value(QStringLiteral("msg")).toString();
    result.error = msg.isEmpty() ? QStringLiteral("获取用户信息失败") : msg;
    return result;
  }

  const QJsonObject data = root.value(QStringLiteral("data")).toObject();
  result.auth_user_id = data.value(QStringLiteral("id")).toString().trimmed();
  result.auth_user_name = data.value(QStringLiteral("name")).toString().trimmed();
  result.owner = data.value(QStringLiteral("owner")).toString().trimmed();
  result.display_name = data.value(QStringLiteral("displayName")).toString().trimmed();
  result.phone = data.value(QStringLiteral("phone")).toString().trimmed();
  result.email = data.value(QStringLiteral("email")).toString().trimmed();
  if (result.auth_user_id.isEmpty() || result.auth_user_name.isEmpty() || result.owner.isEmpty()) {
    result.auth_user_id.clear();
    result.error = QStringLiteral("用户信息缺少必要字段");
    return result;
  }
  result.ok = true;
  return result;
}

CasdoorClient::UserSearchResult CasdoorClient::SearchUser(const QString& owner,
                                                          const QString& user_name,
                                                          const QString& token) const {
  UserSearchResult result;
  if (!Enabled()) {
    result.error = QStringLiteral("Casdoor 服务未配置");
    return result;
  }
  if (owner.trimmed().isEmpty()) {
    result.error = QStringLiteral("会话缺少组织信息，请重新登录 (dv auth login)");
    return result;
  }
  if (user_name.trimmed().isEmpty()) {
    result.error = QStringLiteral("用户名不能为空");
    return result;
  }

  QUrl url(base_url_ + QStringLiteral("/api/get-user"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("id"),
                     owner.trimmed() + QLatin1Char('/') + user_name.trimmed());
  query.addQueryItem(QStringLiteral("access_token"), token);
  url.setQuery(query);

  const HttpGetResult resp = DoGet(url, token);
  if (resp.timed_out) {
    result.error = QStringLiteral("请求超时: /api/get-user");
    return result;
  }
  if (resp.network_error) {
    // casdoor 对不存在的用户返回 404，视为“明确未找到”。
    if (resp.http_code == 404) {
      result.ok = true;
      result.exist = false;
      return result;
    }
    result.error =
        resp.error_text.isEmpty() ? QStringLiteral("网络请求失败: /api/get-user") : resp.error_text;
    return result;
  }

  const QJsonDocument doc = QJsonDocument::fromJson(resp.body);
  if (!doc.isObject()) {
    result.error = QStringLiteral("解析用户信息失败");
    return result;
  }
  const QJsonObject root = doc.object();
  if (root.value(QStringLiteral("status")).toString().toLower() != QStringLiteral("ok") ||
      !root.value(QStringLiteral("data")).isObject()) {
    // 未找到用户。
    result.ok = true;
    result.exist = false;
    return result;
  }

  const QJsonObject data = root.value(QStringLiteral("data")).toObject();
  result.auth_user_id = data.value(QStringLiteral("id")).toString().trimmed();
  result.auth_user_name = data.value(QStringLiteral("name")).toString().trimmed();
  result.display_name = data.value(QStringLiteral("displayName")).toString().trimmed();
  if (result.auth_user_id.isEmpty() || result.auth_user_name.isEmpty()) {
    result.error = QStringLiteral("检索结果缺少必要字段，请联系管理员");
    return result;
  }

  // Casdoor 底层数据库排序规则大小写不敏感（如 MySQL utf8mb4_general_ci），
  // GET /api/get-user?id=owner/name 会把 "hh" 匹配到实际用户 "HH" 并返回其规范
  // 用户名。这里按大小写敏感比对返回的规范用户名与请求值，避免把大小写不一致的
  // 输入误解析成另一个用户；不一致时视为“明确未找到”。
  if (result.auth_user_name != user_name.trimmed()) {
    result.ok = true;
    result.exist = false;
    result.auth_user_id.clear();
    result.auth_user_name.clear();
    result.display_name.clear();
    return result;
  }

  result.ok = true;
  result.exist = true;
  return result;
}

}  // namespace bridge
