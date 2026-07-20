#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_WEB_SESSION_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_WEB_SESSION_H_

#include <QByteArray>
#include <QString>
#include <optional>
#include <string>

// 浏览器侧会话凭据：HttpOnly 的 HMAC-SHA256 签名 cookie。
//
// 为什么不是 JWT：网关既签发也校验，不存在第三方验签需求，一个签名的紧凑串足矣，
// 也就不必为此引入 JWT 库。
//
// 这枚 cookie 只证明"这个浏览器完成过登录、其身份是 uid"；真正的业务凭据
// （access_token）始终留在 session.json 与守护进程内，绝不下发给浏览器。
namespace web {

struct CookieIdentity {
  QString user_id;
  QString user_name;
  qint64 issued_at = 0;
  qint64 expires_at = 0;
};

class SessionSigner {
 public:
  // 从数据目录加载签名密钥；不存在则生成 32 字节随机密钥并以 0600 落盘。
  // 密钥持久化的意义：dvwebd 重启后已登录的浏览器不必重新登录。
  static bool Init(QString* error = nullptr);

  // 签发 cookie 值（不含属性部分）。ttl_seconds 决定过期时间。
  static std::string Issue(const QString& user_id, const QString& user_name, qint64 ttl_seconds);

  // 校验签名与过期时间；任一不通过返回 nullopt。
  static std::optional<CookieIdentity> Verify(const std::string& cookie_value);

  // 完整的 Set-Cookie 头值（含 HttpOnly/SameSite/Path，secure 由是否启用 TLS 决定）。
  static std::string BuildSetCookie(const std::string& cookie_value, qint64 ttl_seconds,
                                    bool secure);
  // 使 cookie 立即失效（登出）。
  static std::string BuildClearCookie(bool secure);

  // 从 Cookie 请求头中取出本服务的 cookie 值。
  static std::string ExtractFromHeader(const std::string& cookie_header);

  static constexpr const char* kCookieName = "dvweb_session";
  // 与后端 token 的典型有效期同量级；过期后浏览器需重新走登录流程。
  static constexpr qint64 kDefaultTtlSeconds = 12 * 60 * 60;

 private:
  static QByteArray secret_;
};

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_WEB_SESSION_H_
