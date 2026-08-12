#include "web/auth_routes.h"

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <map>
#include <mutex>

#include <httplib.h>
#include <openssl/rand.h>

#include "bridge/session_store.h"
#include "cli/commands/auth/common.h"
#include "config/cli_config.h"
#include "web/json_mapper.h"
#include "web/runtime_guard.h"
#include "web/web_session.h"

namespace web {
namespace {

QString Q(const std::string& value) { return QString::fromStdString(value); }

// 回调 URL 上承载 nonce 的查询参数名。挑一个不会与 Casdoor 自身参数
// （code/state）撞名的短名字。
constexpr const char* kStateNonceParam = "dvs";

// 登录回调的一次性 CSRF nonce。
//
// 为什么必须有：/api/auth/callback 是一个 GET，只凭 code 就能完成登录并下发
// cookie。没有 nonce 时，攻击者拿自己的授权码诱导受害者浏览器导航到
// 127.0.0.1 的这个地址即可完成"强制登录"——而且 CompleteLogin 还会覆盖本机
// session.json 并顶替守护进程会话，等于把整台机器切到攻击者账号下。
// SameSite=Strict 挡不住这一手：它是顶层导航"下发"cookie，不是携带 cookie。
//
// nonce 随授权链接一起签发、回调时一次性核销，因此第三方无法伪造一个能被本
// 网关接受的回调 URL。
class LoginStateStore {
 public:
  static LoginStateStore& Instance() {
    static LoginStateStore store;
    return store;
  }

  // 签发一个新 nonce；失败（熵源不可用）返回空串，调用方须据此拒绝出链接。
  std::string Issue() {
    unsigned char raw[16] = {0};
    if (RAND_bytes(raw, sizeof(raw)) != 1) {
      return std::string();
    }
    static const char kHex[] = "0123456789abcdef";
    std::string nonce;
    nonce.reserve(sizeof(raw) * 2);
    for (unsigned char byte : raw) {
      nonce.push_back(kHex[byte >> 4]);
      nonce.push_back(kHex[byte & 0x0F]);
    }
    const int64_t now = QDateTime::currentSecsSinceEpoch();
    std::lock_guard<std::mutex> lock(mutex_);
    EvictLocked(now);
    // 上限兜底：登录链接接口无需认证即可调用，不设上限等于开了一个无界的内存写入口。
    if (pending_.size() >= kMaxPending) {
      pending_.erase(pending_.begin());
    }
    pending_[nonce] = now;
    return nonce;
  }

  // 核销：存在且未过期才算通过，且无论如何都要移除，保证一个 nonce 只能用一次。
  bool Consume(const std::string& nonce) {
    if (nonce.empty()) {
      return false;
    }
    const int64_t now = QDateTime::currentSecsSinceEpoch();
    std::lock_guard<std::mutex> lock(mutex_);
    EvictLocked(now);
    const auto it = pending_.find(nonce);
    if (it == pending_.end()) {
      return false;
    }
    const bool fresh = now - it->second <= kTtlSeconds;
    pending_.erase(it);
    return fresh;
  }

 private:
  // 用户看到授权页后可能会慢慢输密码/过二次验证，给足十分钟。
  static constexpr int64_t kTtlSeconds = 600;
  static constexpr size_t kMaxPending = 256;

  void EvictLocked(int64_t now) {
    for (auto it = pending_.begin(); it != pending_.end();) {
      it = (now - it->second > kTtlSeconds) ? pending_.erase(it) : std::next(it);
    }
  }

  std::mutex mutex_;
  std::map<std::string, int64_t> pending_;
};

void SetJson(httplib::Response* res, int status, const std::string& body) {
  res->status = status;
  res->set_content(body, "application/json; charset=utf-8");
}

void SetError(httplib::Response* res, int code, const QString& message) {
  SetJson(res, HttpStatusForCode(code), ErrorBody(code, message));
}

// 与 dv auth login 同构的授权链接（见 login_command.cpp），但 state 换成网关
// 自己的回调地址：redirect_uri 始终是编译期内置、已在 Casdoor 登记过的账号中心
// 地址（跟桌面客户端、CLI 共用同一个，不用再为网关单独注册），账号中心登录完
// 按 state 把授权码转发回来——这样既不用碰 Casdoor 配置，又能让浏览器端自动
// 完成登录，不必像 CLI 那样手动粘贴授权码。
// 复用同一份 UrlEncode/TrimTrailingSlashes，避免编码规则分叉被 Casdoor 拒绝。
QString BuildAuthUrl(const std::string& callback_url, QString* error) {
  const cli_config::ServerProfile& profile = cli_config::CurrentProfile();
  const std::string sso_base_url = auth_commands::TrimTrailingSlashes(profile.sso_url);
  const std::string client_id = profile.casdoor_client_id;
  const std::string redirect_uri = profile.casdoor_redirect_uri;
  if (sso_base_url.empty() || client_id.empty() || redirect_uri.empty() || callback_url.empty()) {
    *error = QStringLiteral("Casdoor SSO 配置缺失，无法生成登录链接");
    return QString();
  }
  const std::string nonce = LoginStateStore::Instance().Issue();
  if (nonce.empty()) {
    *error = QStringLiteral("无法生成登录随机数（RAND_bytes 失败）");
    return QString();
  }
  // nonce 挂在 state 承载的回跳地址上：账号中心按 state 原样转发，因此它会随
  // 授权码一起回到 /api/auth/callback 的查询串里（见 kStateNonceParam）。
  const std::string callback_with_nonce =
      callback_url + (callback_url.find('?') == std::string::npos ? "?" : "&") +
      std::string(kStateNonceParam) + "=" + nonce;
  return Q(sso_base_url +
           "/login/oauth/authorize?client_id=" + auth_commands::UrlEncode(client_id) +
           "&response_type=code&redirect_uri=" + auth_commands::UrlEncode(redirect_uri) +
           "&scope=read&state=" + auth_commands::UrlEncode(callback_with_nonce));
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
  const std::string callback_url = config.callback_url;
  const bool secure_cookie = config.TlsEnabled();

  // 登录链接，供前端拿到后整页跳转。
  server->Get("/api/auth/login-url",
              [callback_url](const httplib::Request&, httplib::Response& res) {
                QString error;
                const QString url = BuildAuthUrl(callback_url, &error);
                if (url.isEmpty()) {
                  SetError(&res, 1, error);
                  return;
                }
                QJsonObject body;
                body.insert(QStringLiteral("authUrl"), url);
                SetJson(&res, 200, Dump(body));
              });

  // Casdoor 账号中心按 state 转发回来的登录路径，浏览器直接导航过来。
  server->Get("/api/auth/callback", [ctx, secure_cookie](const httplib::Request& req,
                                                         httplib::Response& res) {
    // nonce 必须先于一切校验：核销失败说明这次回调不是由本网关发出的授权链接
    // 引导来的，此时连 code 都不该拿去换 token——那一步就已经产生副作用
    // （顶替守护进程会话、覆写 session.json）。
    if (!LoginStateStore::Instance().Consume(req.get_param_value(kStateNonceParam))) {
      res.status = 302;
      res.set_header("Location", "/?error=" + auth_commands::UrlEncode(
                                                  "登录请求已失效或来源不可信，请重新发起登录"));
      return;
    }
    const LoginResult login = CompleteLogin(ctx, Q(req.get_param_value("code")));
    if (!login.ok) {
      // 回调是浏览器直接导航过来的，返回 JSON 体验很差：跳回登录页并带上原因。
      res.status = 302;
      res.set_header("Location",
                     "/?error=" + auth_commands::UrlEncode(login.message.toStdString()));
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
