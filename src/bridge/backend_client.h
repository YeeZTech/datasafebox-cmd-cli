#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_BACKEND_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_BACKEND_CLIENT_H_

#include <QJsonObject>
#include <QString>

namespace bridge {

// 登录/欠费等认证侧后端接口的同步封装：登录回调换 token、欠费检查。
// 用户信息与按用户名检索用户走 casdoor（见 CasdoorClient，与桌面端一致）；
// 安全域/审核/消息等业务数据统一走 DSCC-SDK，均不在此处。
class BackendClient {
 public:
  struct LoginResult {
    bool ok = false;
    QString error;
    QString token;
    QString refresh_token;
  };

  // /api/user/arrears/overview 的原始返回。该接口本身永远回 200（它只校验登录态，
  // 不做欠费拦截），欠费判定全在 data 里——602 只从写接口（建域/审核等）上抛出来。
  struct ArrearsOverview {
    bool ok = false;
    bool is_arrears = false;  // data.isArrears：余额 < 0
    bool is_paused = false;   // data.isPaused：超信用额度且已过 7 天缓冲期，已停服
    double balance = 0.0;     // data.balance，可为负
    QJsonObject data;         // 原样带出，供上层取 owedInstances / graceEndTime 等
    QString error;
  };

  struct ArrearsResult {
    bool ok = false;
    // 账号已停服（overview 的 isPaused），操作受限。
    bool blocked = false;
    QString message;
    QString error;
  };

  explicit BackendClient(const QString& api_base_url);

  bool Enabled() const { return !api_base_url_.isEmpty(); }

  LoginResult Login(const QString& auth_code) const;
  ArrearsOverview GetArrearsOverview(const QString& token) const;
  // GetArrearsOverview 的判定版：只回答"这次操作能不能做"。
  ArrearsResult CheckArrears(const QString& token) const;

 private:
  struct Response {
    bool ok = false;  // HTTP 2xx 且业务 resultCode == 200
    int http_code = 0;
    int result_code = 0;  // 后端业务码，200 成功，602 欠费停服
    QString result_desc;
    QJsonObject data;
    QString error;
  };

  Response Post(const QString& path, const QJsonObject& payload,
                const QString& token = QString()) const;

  QString api_base_url_;
};

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_BACKEND_CLIENT_H_
