// 会话 cookie 的签名/校验契约。这段逻辑是网关的认证边界：一旦签名可被伪造或
// 篡改可被接受，任何人都能冒充任意用户。真实登录需要 Casdoor 凭据、无法在
// 单元测试里跑通，故在此直接覆盖签发/校验的全部判定分支。
#include <QCoreApplication>
#include <cstdlib>
#include <iostream>
#include <string>

#include "web/web_session.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

}  // namespace

int main(int argc, char* argv[]) {
  // SessionSigner::Init 会把密钥落到数据根下，测试期间指向临时目录，避免污染
  // 真实环境的密钥（否则会导致已登录的浏览器会话被无声失效）。
  const std::string tmp_dir = "/tmp/dv_web_session_contract";
  ::setenv("DV_DATA_DIR", tmp_dir.c_str(), 1);
  QCoreApplication app(argc, argv);  // app_paths / QFile 需要 Qt 运行时

  QString error;
  CHECK_OR_FAIL(web::SessionSigner::Init(&error),
                "SessionSigner::Init should succeed: " + error.toStdString());

  // 正常签发 -> 校验通过，且身份字段可还原。
  const std::string cookie =
      web::SessionSigner::Issue(QStringLiteral("user-1"), QStringLiteral("alice"), 3600);
  CHECK_OR_FAIL(!cookie.empty(), "Issue should produce a cookie value");
  const auto identity = web::SessionSigner::Verify(cookie);
  CHECK_OR_FAIL(identity.has_value(), "a freshly issued cookie should verify");
  CHECK_OR_FAIL(identity->user_id == QStringLiteral("user-1"), "user_id should round-trip");
  CHECK_OR_FAIL(identity->user_name == QStringLiteral("alice"), "user_name should round-trip");

  // 篡改载荷（哪怕只改一个字符）必须被签名挡住。
  {
    std::string tampered = cookie;
    const size_t dot = tampered.rfind('.');
    CHECK_OR_FAIL(dot != std::string::npos, "cookie should contain a signature separator");
    tampered[0] = (tampered[0] == 'a' ? 'b' : 'a');
    CHECK_OR_FAIL(!web::SessionSigner::Verify(tampered).has_value(),
                  "a tampered payload must be rejected");
  }

  // 篡改签名同样必须被拒绝。翻转的是签名的首字符而不是末字符：签名是 32 字节
  // HMAC 的 base64url（无填充）编码，43 个字符里最后一个只承载 4 个有效比特，
  // 低 2 位在解码时被丢弃。当末字符恰好是 'A' 时（HMAC 末字节低 4 位为 0，约
  // 1/16 的概率）把它改成 'B' 解出的仍是同一串字节，签名照样通过，这一断言就会
  // 随机失败。首字符的 6 个比特全部落在第 0 字节里，改动必然改变解码结果。
  {
    std::string tampered = cookie;
    const size_t dot = tampered.rfind('.');
    CHECK_OR_FAIL(dot != std::string::npos && dot + 1 < tampered.size(),
                  "cookie should contain a non-empty signature");
    const size_t sig = dot + 1;
    tampered[sig] = (tampered[sig] == 'a' ? 'b' : 'a');
    CHECK_OR_FAIL(!web::SessionSigner::Verify(tampered).has_value(),
                  "a tampered signature must be rejected");
  }

  // 结构非法的输入不得让校验崩溃或通过。
  CHECK_OR_FAIL(!web::SessionSigner::Verify("").has_value(), "empty cookie must be rejected");
  CHECK_OR_FAIL(!web::SessionSigner::Verify("no-dot-here").has_value(),
                "cookie without separator must be rejected");
  CHECK_OR_FAIL(!web::SessionSigner::Verify(".").has_value(), "degenerate cookie must be rejected");
  CHECK_OR_FAIL(!web::SessionSigner::Verify("abc.").has_value(),
                "cookie with empty signature must be rejected");

  // 过期 cookie 必须被拒绝（ttl 为负数即已过期）。
  {
    const std::string expired =
        web::SessionSigner::Issue(QStringLiteral("user-1"), QStringLiteral("alice"), -1);
    CHECK_OR_FAIL(!web::SessionSigner::Verify(expired).has_value(),
                  "an expired cookie must be rejected");
  }

  // Cookie 头解析：必须按完整名匹配，不能被同后缀的其它 cookie 骗过。
  {
    const std::string name = web::SessionSigner::kCookieName;
    CHECK_OR_FAIL(web::SessionSigner::ExtractFromHeader(name + "=abc") == "abc",
                  "ExtractFromHeader should read a lone cookie");
    CHECK_OR_FAIL(web::SessionSigner::ExtractFromHeader("other=1; " + name + "=abc; x=2") == "abc",
                  "ExtractFromHeader should read a cookie among others");
    // "x<name>=zzz" 只是后缀相同，绝不能被当成本服务的 cookie。
    CHECK_OR_FAIL(web::SessionSigner::ExtractFromHeader("x" + name + "=zzz").empty(),
                  "ExtractFromHeader must not match a cookie whose name merely ends with ours");
  }

  // Set-Cookie 属性：HttpOnly 阻断 JS 读取，SameSite 抑制 CSRF，Secure 仅在 TLS 下加。
  {
    const std::string set_cookie = web::SessionSigner::BuildSetCookie("v", 3600, false);
    CHECK_OR_FAIL(set_cookie.find("HttpOnly") != std::string::npos, "cookie must be HttpOnly");
    CHECK_OR_FAIL(set_cookie.find("SameSite=Strict") != std::string::npos,
                  "cookie must be SameSite=Strict");
    CHECK_OR_FAIL(set_cookie.find("Secure") == std::string::npos,
                  "cookie must not claim Secure without TLS");
    const std::string secure_cookie = web::SessionSigner::BuildSetCookie("v", 3600, true);
    CHECK_OR_FAIL(secure_cookie.find("Secure") != std::string::npos,
                  "cookie must be Secure under TLS");
    const std::string cleared = web::SessionSigner::BuildClearCookie(false);
    CHECK_OR_FAIL(cleared.find("Max-Age=0") != std::string::npos,
                  "logout cookie must expire immediately");
  }

  std::cout << "web_session_contract passed" << std::endl;
  return 0;
}
