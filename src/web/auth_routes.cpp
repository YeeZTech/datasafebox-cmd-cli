#include "web/auth_routes.h"

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <httplib.h>

#include "bridge/session_store.h"
#include "cli/commands/auth/common.h"
#include "config/cli_config.h"
#include "web/json_mapper.h"
#include "web/runtime_guard.h"
#include "web/web_session.h"

namespace web {
namespace {

QString Q(const std::string& value) { return QString::fromStdString(value); }

void SetJson(httplib::Response* res, int status, const std::string& body) {
  res->status = status;
  res->set_content(body, "application/json; charset=utf-8");
}

void SetError(httplib::Response* res, int code, const QString& message) {
  SetJson(res, HttpStatusForCode(code), ErrorBody(code, message));
}

// 与 dv auth login 逐字节一致的授权链接（见 login_command.cpp）。
// 复用同一份 UrlEncode/TrimTrailingSlashes，避免编码规则分叉被 Casdoor 拒绝。
QString BuildAuthUrl(const std::string& redirect_uri_override, QString* error) {
  const cli_config::ServerProfile& profile = cli_config::CurrentProfile();
  const std::string sso_base_url = auth_commands::TrimTrailingSlashes(profile.sso_url);
  const std::string client_id = profile.casdoor_client_id;
  // 启用回调模式时用网关自己的回调地址，否则沿用编译期内置的地址。
  const std::string redirect_uri = redirect_uri_override.empty()
                                       ? std::string(profile.casdoor_redirect_uri)
                                       : redirect_uri_override;
  const std::string state_url = profile.casdoor_state_url;
  if (sso_base_url.empty() || client_id.empty() || redirect_uri.empty() || state_url.empty()) {
    *error = QStringLiteral("Casdoor SSO 配置缺失，无法生成登录链接");
    return QString();
  }
  return Q(sso_base_url +
           "/login/oauth/authorize?client_id=" + auth_commands::UrlEncode(client_id) +
           "&response_type=code&redirect_uri=" + auth_commands::UrlEncode(redirect_uri) +
           "&scope=read&state=" + auth_commands::UrlEncode(state_url));
}

// 授权码 -> 完整登录。严格复刻 login_command.cpp 的顺序与校验。
// 成功时回填 session 并返回空错误；失败时返回 (code, message)。
struct LoginResult {
  bool ok = false;
  int code = 1;
  QString message;
  bridge::Session session;
};

LoginResult CompleteLogin(const cli_support::AppContext& ctx, const QString& auth_code) {
  LoginResult result;
  if (auth_code.trimmed().isEmpty()) {
    result.code = 2;
    result.message = QStringLiteral("授权码不能为空");
    return result;
  }
  if (!ctx.backend.Enabled()) {
    result.message = QStringLiteral("后端接口未启用，无法完成授权登录");
    return result;
  }

  const auto login_result = ctx.backend.Login(auth_code.trimmed());
  if (!login_result.ok) {
    result.message = QStringLiteral("调用 /api/user/login/callback 失败: ") + login_result.error;
    return result;
  }

  const auto info = ctx.casdoor.ResolveAccount(login_result.token);
  if (!info.ok) {
    result.message = QStringLiteral("获取用户信息失败: ") + info.error;
    return result;
  }
  if (info.auth_user_id.isEmpty()) {
    result.message = QStringLiteral("Casdoor 返回 auth_user_id 为空，无法完成登录");
    return result;
  }

  bridge::Session session;
  session.user_id = info.auth_user_id;
  session.user_name = info.auth_user_name;
  session.display_name = info.display_name;
  session.avatar = info.avatar;
  // owner(casdoor 组织)缺失会导致后续按用户名检索用户失败，登录时就必须带上。
  session.owner = info.owner;
  session.access_token = login_result.token;
  session.refresh_token = login_result.refresh_token;
  session.server_url = QLatin1String(cli_config::CurrentProfile().api_base_url);
  session.login_time = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

  QString save_error;
  if (!bridge::session_store::Save(session, &save_error)) {
    result.message = QStringLiteral("无法保存登录会话: ") + save_error;
    return result;
  }

  // 把会话交给守护进程，使其立即采用；守护进程不可达时登录不算成功——网关的
  // 所有业务都要经它完成，此时放行只会让用户在后续每个操作上遇到失败。
  QString daemon_error;
  if (!ctx.bridge.Login(session, &daemon_error)) {
    result.message = QStringLiteral("守护进程未就绪，登录未生效: ") + daemon_error;
    return result;
  }

  result.ok = true;
  result.code = 0;
  result.session = session;
  return result;
}

QJsonObject SessionJson(const bridge::Session& session) {
  QJsonObject object;
  object.insert(QStringLiteral("userId"), session.user_id);
  object.insert(QStringLiteral("userName"), session.user_name);
  object.insert(QStringLiteral("displayName"), session.display_name);
  object.insert(QStringLiteral("avatar"), session.avatar);
  object.insert(QStringLiteral("loginTime"), session.login_time);
  object.insert(QStringLiteral("env"), cli_config::CurrentEnvId());
  return object;
}

}  // namespace

void RegisterAuthRoutes(httplib::Server* server, const cli_support::AppContext& ctx,
                        const ServerConfig& config) {
  const std::string redirect_uri = config.redirect_uri;
  const bool secure_cookie = config.TlsEnabled();

  // 登录链接 + 当前登录模式，供前端渲染登录页。
  server->Get(
      "/api/auth/login-url", [redirect_uri](const httplib::Request&, httplib::Response& res) {
        QString error;
        const QString url = BuildAuthUrl(redirect_uri, &error);
        if (url.isEmpty()) {
          SetError(&res, 1, error);
          return;
        }
        QJsonObject body;
        body.insert(QStringLiteral("authUrl"), url);
        // paste: 用户回填授权码；redirect: Casdoor 直接回调网关。
        body.insert(QStringLiteral("mode"),
                    redirect_uri.empty() ? QStringLiteral("paste") : QStringLiteral("redirect"));
        SetJson(&res, 200, Dump(body));
      });

  // 默认登录路径：前端回填授权码。
  server->Post(
      "/api/auth/code", [ctx, secure_cookie](const httplib::Request& req, httplib::Response& res) {
        QJsonParseError parse_error{};
        const QJsonDocument document =
            QJsonDocument::fromJson(QByteArray::fromStdString(req.body), &parse_error);
        if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
          SetError(&res, 2, QStringLiteral("请求体不是合法 JSON"));
          return;
        }
        const QString code = document.object().value(QStringLiteral("code")).toString();

        const LoginResult login = CompleteLogin(ctx, code);
        if (!login.ok) {
          SetError(&res, login.code, login.message);
          return;
        }

        res.set_header("Set-Cookie",
                       SessionSigner::BuildSetCookie(
                           SessionSigner::Issue(login.session.user_id, login.session.user_name,
                                                SessionSigner::kDefaultTtlSeconds),
                           SessionSigner::kDefaultTtlSeconds, secure_cookie));
        SetJson(&res, 200, Dump(SessionJson(login.session)));
      });

  // 可选登录路径：Casdoor 重定向回调。仅在配置了 redirect_uri 时注册，
  // 因为该地址必须已在 Casdoor 应用里注册过才可能被回调到。
  if (!redirect_uri.empty()) {
    server->Get("/api/auth/callback", [ctx, secure_cookie](const httplib::Request& req,
                                                           httplib::Response& res) {
      const LoginResult login = CompleteLogin(ctx, Q(req.get_param_value("code")));
      if (!login.ok) {
        // 回调是浏览器直接导航过来的，返回 JSON 体验很差：跳回登录页并带上原因。
        res.status = 302;
        res.set_header("Location",
                       "/login?error=" + auth_commands::UrlEncode(login.message.toStdString()));
        return;
      }
      res.set_header("Set-Cookie",
                     SessionSigner::BuildSetCookie(
                         SessionSigner::Issue(login.session.user_id, login.session.user_name,
                                              SessionSigner::kDefaultTtlSeconds),
                         SessionSigner::kDefaultTtlSeconds, secure_cookie));
      res.status = 302;
      res.set_header("Location", "/");
    });
  }

  // 当前会话，供前端启动时判断是否已登录。
  server->Get("/api/auth/session", [ctx](const httplib::Request& req, httplib::Response& res) {
    const auto cookie =
        SessionSigner::Verify(SessionSigner::ExtractFromHeader(req.get_header_value("Cookie")));
    const GuardOutcome outcome = RuntimeGuard::Prepare(ctx, cookie);
    if (!outcome.ok) {
      SetError(&res, outcome.code, outcome.message);
      return;
    }
    SetJson(&res, 200, Dump(SessionJson(outcome.session)));
  });

  server->Post("/api/auth/logout",
               [ctx, secure_cookie](const httplib::Request&, httplib::Response& res) {
                 QString error;
                 // 即使守护进程侧登出失败，也要清掉本地会话与 cookie：让浏览器确定地回到未登录态。
                 ctx.bridge.Logout(&error);
                 bridge::session_store::Clear();
                 res.set_header("Set-Cookie", SessionSigner::BuildClearCookie(secure_cookie));
                 QJsonObject body;
                 body.insert(QStringLiteral("ok"), true);
                 SetJson(&res, 200, Dump(body));
               });
}

}  // namespace web
