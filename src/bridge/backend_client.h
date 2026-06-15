#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_BACKEND_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_BACKEND_CLIENT_H_

#include <QJsonObject>
#include <QString>

namespace bridge {

// 登录/用户检索等认证侧后端接口的同步封装。与桌面端 CasdoorHelper 的
// 职责对应：登录回调换 token、获取用户信息、按用户名搜索用户、欠费检查。
// 安全域/审核/消息等业务数据统一走 DSCC-SDK，不在此处。
class BackendClient {
 public:
  struct LoginResult {
    bool ok = false;
    QString error;
    QString token;
    QString refresh_token;
  };

  struct UserInfoResult {
    bool ok = false;
    QString error;
    QString auth_user_id;
    QString auth_user_name;
    QString display_name;
    QString phone;
    QString email;
    QString last_signin_time;
  };

  struct UserSearchResult {
    bool ok = false;
    QString error;
    bool exist = false;
    QString auth_user_id;
    QString auth_user_name;
    QString display_name;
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
  UserInfoResult UserInfo(const QString& token) const;
  UserSearchResult SearchUser(const QString& token, const QString& user_name) const;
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
