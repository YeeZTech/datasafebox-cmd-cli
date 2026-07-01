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

  struct ArrearsResult {
    bool ok = false;
    // 后端返回 602 时为 true：账号欠费停服，操作受限。
    bool blocked = false;
    QString message;
    QString error;
  };

  explicit BackendClient(const QString& api_base_url);

  bool Enabled() const { return !api_base_url_.isEmpty(); }

  LoginResult Login(const QString& auth_code) const;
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
