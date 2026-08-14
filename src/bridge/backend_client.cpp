#include "bridge/backend_client.h"

#include <QEventLoop>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <cmath>

namespace bridge {
namespace {

constexpr int kHttpTimeoutMs = 30 * 1000;

QString TrimTrailingSlashes(QString value) {
  while (value.endsWith(QLatin1Char('/'))) {
    value.chop(1);
  }
  return value;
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

BackendClient::ArrearsOverview BackendClient::GetArrearsOverview(const QString& token) const {
  ArrearsOverview result;
  const Response resp = Post(QStringLiteral("/api/user/arrears/overview"), QJsonObject(), token);
  if (!resp.ok) {
    result.error = resp.error;
    return result;
  }
  result.ok = true;
  result.data = resp.data;
  result.is_arrears = resp.data.value(QStringLiteral("isArrears")).toBool();
  result.is_paused = resp.data.value(QStringLiteral("isPaused")).toBool();
  // balance 是后端的 BigDecimal。Jackson 默认按数字序列化，但同一份契约里
  // expireTime 之类的字段就存在 Long/Timestamp 混用，这里宽容点解析，别让一个
  // 序列化配置的变动把金额静默变成 0。
  const QJsonValue balance = resp.data.value(QStringLiteral("balance"));
  result.balance = balance.isString() ? balance.toString().toDouble() : balance.toDouble();
  return result;
}

BackendClient::ArrearsResult BackendClient::CheckArrears(const QString& token) const {
  ArrearsResult result;
  // 停服与否只能从 data.isPaused 读。曾经这里判的是 resp.result_code == 602，
  // 而 /user/arrears/overview 从不返回 602（后端 BillingServiceImpl.getArrearsOverview
  // 只调 requireLoginUser），于是这道拦截从未真正拦住过任何东西。
  const ArrearsOverview overview = GetArrearsOverview(token);
  if (!overview.ok) {
    result.error = overview.error;
    return result;
  }
  if (overview.is_paused) {
    result.blocked = true;
    // 与后端 MessageConstant.ACCOUNT_ARREARS_OPERATE_LIMITED 的拼法保持一致。
    result.message = QStringLiteral("账号欠费停服，操作受限。欠费金额：%1")
                         .arg(QString::number(std::abs(overview.balance), 'f', 2));
    return result;
  }
  result.ok = true;
  return result;
}

}  // namespace bridge
