#include "bridge/backend_client.h"

#include <QEventLoop>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace bridge {
namespace {

constexpr int kHttpTimeoutMs = 30 * 1000;

QString TrimTrailingSlashes(QString value) {
  while (value.endsWith(QLatin1Char('/'))) {
    value.chop(1);
  }
  return value;
}

QString FirstMeaningfulString(const QJsonObject& obj, std::initializer_list<const char*> keys) {
  for (const char* key : keys) {
    const QJsonValue value = obj.value(QLatin1String(key));
    QString text;
    if (value.isString()) {
      text = value.toString().trimmed();
    } else if (value.isDouble()) {
      text = QString::number(value.toVariant().toLongLong());
    }
    if (!text.isEmpty() && text.compare(QStringLiteral("null"), Qt::CaseInsensitive) != 0) {
      return text;
    }
  }
  return QString();
}

}  // namespace

BackendClient::BackendClient(const QString& api_base_url)
    : api_base_url_(TrimTrailingSlashes(api_base_url.trimmed())) {}

BackendClient::Response BackendClient::Post(const QString& path, const QJsonObject& payload,
                                            const QString& token) const {
  Response response;
  if (!Enabled()) {
    response.error = QStringLiteral("后端接口未配置");
    return response;
  }

  QNetworkAccessManager manager;
  QNetworkRequest request(QUrl(api_base_url_ + path));
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  if (!token.isEmpty()) {
    request.setRawHeader("token", token.toUtf8());
  }

  QNetworkReply* reply =
      manager.post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));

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

  response.http_code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  const QByteArray body = reply->readAll();
  const QNetworkReply::NetworkError net_error = reply->error();
  const QString net_error_text = reply->errorString();
  reply->deleteLater();

  if (net_error == QNetworkReply::OperationCanceledError) {
    response.error = QStringLiteral("请求超时: %1").arg(path);
    return response;
  }

  QJsonParseError parse_error{};
  const QJsonDocument doc = QJsonDocument::fromJson(body, &parse_error);
  if (parse_error.error == QJsonParseError::NoError && doc.isObject()) {
    const QJsonObject root = doc.object();
    response.result_code = root.value(QStringLiteral("resultCode")).toInt();
    response.result_desc = root.value(QStringLiteral("resultDesc")).toString();
    if (root.value(QStringLiteral("data")).isObject()) {
      response.data = root.value(QStringLiteral("data")).toObject();
    }
  }

  if (net_error != QNetworkReply::NoError && response.result_code == 0) {
    response.error =
        net_error_text.isEmpty() ? QStringLiteral("网络请求失败: %1").arg(path) : net_error_text;
    return response;
  }

  if (response.result_code == 602 && response.result_desc.isEmpty()) {
    response.result_desc = QStringLiteral("账号欠费停服，操作受限");
  }

  response.ok =
      response.http_code >= 200 && response.http_code < 300 && response.result_code == 200;
  if (!response.ok && response.error.isEmpty()) {
    response.error = !response.result_desc.isEmpty()
                         ? response.result_desc
                         : QStringLiteral("http %1").arg(response.http_code);
  }
  return response;
}

BackendClient::LoginResult BackendClient::Login(const QString& auth_code) const {
  LoginResult result;
  if (auth_code.trimmed().isEmpty()) {
    result.error = QStringLiteral("授权码不能为空");
    return result;
  }

  QJsonObject payload;
  payload.insert(QStringLiteral("code"), auth_code.trimmed());
  const Response resp = Post(QStringLiteral("/api/user/login/callback"), payload);
  if (!resp.ok) {
    result.error = resp.error;
    return result;
  }

  result.token = resp.data.value(QStringLiteral("token")).toString();
  result.refresh_token = resp.data.value(QStringLiteral("refreshToken")).toString();
  if (result.token.isEmpty()) {
    result.error = QStringLiteral("后端未返回 token");
    return result;
  }
  result.ok = true;
  return result;
}

BackendClient::UserInfoResult BackendClient::UserInfo(const QString& token) const {
  UserInfoResult result;
  const Response resp = Post(QStringLiteral("/api/user/info"), QJsonObject(), token);
  if (!resp.ok) {
    result.error = resp.error;
    return result;
  }

  result.auth_user_id = FirstMeaningfulString(resp.data, {"authUserId", "id", "casdoorId"});
  result.auth_user_name = FirstMeaningfulString(resp.data, {"authUserName", "name", "casdoorName"});
  result.display_name = FirstMeaningfulString(resp.data, {"displayName", "userDisplayName"});
  result.phone = FirstMeaningfulString(resp.data, {"phone"});
  result.email = FirstMeaningfulString(resp.data, {"email"});
  result.last_signin_time = FirstMeaningfulString(resp.data, {"lastSigninTime"});
  result.ok = true;
  return result;
}

BackendClient::UserSearchResult BackendClient::SearchUser(const QString& token,
                                                          const QString& user_name) const {
  UserSearchResult result;
  if (user_name.trimmed().isEmpty()) {
    result.error = QStringLiteral("用户名不能为空");
    return result;
  }

  QJsonObject payload;
  payload.insert(QStringLiteral("userName"), user_name.trimmed());
  const Response resp = Post(QStringLiteral("/api/user/searchUserByName"), payload, token);
  if (!resp.ok) {
    result.error = resp.error;
    return result;
  }

  const QJsonValue exist = resp.data.value(QStringLiteral("exist"));
  result.exist = exist.toBool() || exist.toInt() == 1 ||
                 exist.toString().compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
  result.auth_user_id = FirstMeaningfulString(resp.data, {"authUserId", "casdoorId", "id"});
  result.auth_user_name = FirstMeaningfulString(resp.data, {"authUserName", "casdoorName", "name"});
  result.display_name =
      FirstMeaningfulString(resp.data, {"userDisplayName", "displayName", "name"});
  result.ok = true;
  return result;
}

BackendClient::ArrearsResult BackendClient::CheckArrears(const QString& token) const {
  ArrearsResult result;
  const Response resp = Post(QStringLiteral("/api/user/arrears/overview"), QJsonObject(), token);
  if (resp.ok) {
    result.ok = true;
    return result;
  }
  if (resp.result_code == 602) {
    result.blocked = true;
    result.message = resp.result_desc;
    return result;
  }
  result.error = resp.error;
  return result;
}

}  // namespace bridge
