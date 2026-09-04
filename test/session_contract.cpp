// 登录态判定与会话往返的契约。这两条是同一个 bug 的两半，都曾在生产上出过事：
//  - 过期判定：whoami 只看会话文件存不存在、业务命令看 JWT 的 exp，两边对"已登录"
//    的定义不同，于是 whoami 说已登录、domain list 说登录已过期；
//  - 字段往返：Session 里新增的 owner 没同步加进 LoginRequest，守护进程用请求重建
//    Session 覆写 session.json 时把它抹掉，导致每次 dv auth login 都不肯短路。
// 真实登录需要 Casdoor 凭据、跑不进单元测试，故在此直接覆盖这两处判定本身。
#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdlib>
#include <iostream>
#include <string>

#include "bridge/jwt_claims.h"
#include "bridge/session_proto.h"
#include "bridge/session_store.h"
#include "dvagent.pb.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

// 拼一个只有 payload 有意义的 JWT：IsJwtExpired 不校验签名，只读 claims。
QString MakeJwt(const QJsonObject& claims) {
  const QByteArray payload =
      QJsonDocument(claims)
          .toJson(QJsonDocument::Compact)
          .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
  return QStringLiteral("header.") + QString::fromLatin1(payload) + QStringLiteral(".signature");
}

QString JwtExpiringIn(qint64 seconds_from_now) {
  QJsonObject claims;
  claims.insert(QStringLiteral("exp"),
                static_cast<double>(QDateTime::currentSecsSinceEpoch() + seconds_from_now));
  return MakeJwt(claims);
}

}  // namespace

int main(int argc, char* argv[]) {
  // session_store 写在数据根下，测试期间指向临时目录，避免覆盖真实登录会话。
  const std::string tmp_dir = "/tmp/dv_session_contract";
  ::setenv("DV_DATA_DIR", tmp_dir.c_str(), 1);
  QCoreApplication app(argc, argv);  // app_paths / QFile 需要 Qt 运行时

  // ---- IsJwtExpired ----

  CHECK_OR_FAIL(bridge::IsJwtExpired(JwtExpiringIn(-3600)),
                "an hour-old exp should be reported expired");
  CHECK_OR_FAIL(!bridge::IsJwtExpired(JwtExpiringIn(3600)),
                "an exp an hour out should not be reported expired");

  // 时钟偏差窗口（30s）：刚过期一点点仍算有效，超出窗口才算过期。本机时钟比
  // 签发方快几秒是常态，没有这个窗口就会把有效会话误判成过期。
  CHECK_OR_FAIL(!bridge::IsJwtExpired(JwtExpiringIn(-5)),
                "an exp 5s in the past is inside the clock-skew window");
  CHECK_OR_FAIL(bridge::IsJwtExpired(JwtExpiringIn(-120)),
                "an exp 2min in the past is outside the clock-skew window");

  // fail-open：读不出 exp 时不本地拦截，交服务端裁决。误判成"过期"会把能用的
  // 会话挡在门外，比放行更糟。
  CHECK_OR_FAIL(!bridge::IsJwtExpired(MakeJwt(QJsonObject())), "no exp claim should fail open");
  CHECK_OR_FAIL(!bridge::IsJwtExpired(QStringLiteral("opaque-token")),
                "a non-JWT token should fail open");
  CHECK_OR_FAIL(!bridge::IsJwtExpired(QString()), "an empty token should fail open");

  // ---- Session <-> LoginRequest 往返 ----

  // 守护进程收到 LoginRequest 后是用它重建 Session 并覆写 session.json 的：
  // 任何一个字段没送到，就等于登录成功的瞬间把它从磁盘上抹掉。
  bridge::Session session;
  session.user_id = QStringLiteral("user-1");
  session.user_name = QStringLiteral("dsid_test");
  session.display_name = QStringLiteral("测试用户");
  session.avatar = QStringLiteral("https://example.invalid/a.png");
  session.owner = QStringLiteral("dianshu");
  session.access_token = JwtExpiringIn(3600);
  session.refresh_token = QStringLiteral("refresh-token");
  session.server_url = QStringLiteral("https://example.invalid");
  session.login_time = QStringLiteral("2026-09-04 08:11:10");

  // 走的就是生产代码本身：DsccBridge::Login 用 SessionToLoginRequest 填充，
  // DvAgentServiceImpl::Login 用 SessionFromLoginRequest 还原。测试若自带一份
  // 转换逻辑，漏字段的回归照样能溜过去。
  dvagent::v1::LoginRequest req;
  bridge::SessionToLoginRequest(session, &req);
  const bridge::Session rebuilt = bridge::SessionFromLoginRequest(req);

  // owner 是这条测试的正主：它一空，dv auth login 就永远不肯短路。
  CHECK_OR_FAIL(rebuilt.owner == session.owner, "owner must survive the LoginRequest round-trip");
  CHECK_OR_FAIL(rebuilt.avatar == session.avatar,
                "avatar must survive the LoginRequest round-trip");
  CHECK_OR_FAIL(rebuilt.login_time == session.login_time,
                "login_time must survive the LoginRequest round-trip");
  CHECK_OR_FAIL(rebuilt.user_id == session.user_id, "user_id must survive the round-trip");
  CHECK_OR_FAIL(rebuilt.user_name == session.user_name, "user_name must survive the round-trip");
  CHECK_OR_FAIL(rebuilt.display_name == session.display_name,
                "display_name must survive the round-trip");
  CHECK_OR_FAIL(rebuilt.access_token == session.access_token,
                "access_token must survive the round-trip");
  CHECK_OR_FAIL(rebuilt.refresh_token == session.refresh_token,
                "refresh_token must survive the round-trip");
  CHECK_OR_FAIL(rebuilt.server_url == session.server_url, "server_url must survive the round-trip");

  // LoginRequest 必须与 Session 字段数一致。往 Session 加字段却漏加 proto 字段
  // 时在这里就炸掉（转换函数编译得过、字段却没地方放），而不是等到用户登录后
  // 发现字段被抹了。改了字段数就得同时改这两处 —— 这正是要强制的那一眼。
  CHECK_OR_FAIL(dvagent::v1::LoginRequest::descriptor()->field_count() == 9,
                "LoginRequest field count changed: keep it aligned with bridge::Session");

  // 旧版 dv 不带 login_time：还原时必须回退到当前时间，不能落一个空字符串到
  // session.json（whoami 会因此少一行登录时间）。
  {
    dvagent::v1::LoginRequest legacy;
    bridge::SessionToLoginRequest(session, &legacy);
    legacy.clear_login_time();
    const bridge::Session restored = bridge::SessionFromLoginRequest(legacy);
    CHECK_OR_FAIL(!restored.login_time.isEmpty(),
                  "an absent login_time must fall back to the current time");
    CHECK_OR_FAIL(restored.owner == session.owner,
                  "owner must survive even when login_time is absent");
  }

  // ---- session_store 落盘往返 ----

  QString save_error;
  CHECK_OR_FAIL(bridge::session_store::Save(session, &save_error),
                "Save should succeed: " + save_error.toStdString());
  const auto loaded = bridge::session_store::Load();
  CHECK_OR_FAIL(loaded.has_value(), "a saved session should load back");
  CHECK_OR_FAIL(loaded->owner == session.owner, "owner must survive the session.json round-trip");
  CHECK_OR_FAIL(loaded->avatar == session.avatar,
                "avatar must survive the session.json round-trip");
  CHECK_OR_FAIL(loaded->refresh_token == session.refresh_token,
                "refresh_token must survive the session.json round-trip");
  CHECK_OR_FAIL(loaded->login_time == session.login_time,
                "login_time must survive the session.json round-trip");
  CHECK_OR_FAIL(loaded->IsValid(), "a saved session should be valid");

  // 缺 access_token 的会话不算登录态：IsValid 是所有登录判定的第一道门。
  bridge::Session tokenless = session;
  tokenless.access_token.clear();
  CHECK_OR_FAIL(!tokenless.IsValid(), "a session without an access token is not valid");

  CHECK_OR_FAIL(bridge::session_store::Clear(), "Clear should succeed");
  CHECK_OR_FAIL(!bridge::session_store::Load().has_value(), "a cleared session should not load");

  std::cout << "session_contract: ok" << std::endl;
  return 0;
}
