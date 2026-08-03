#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_SESSION_STORE_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_SESSION_STORE_H_

#include <QString>
#include <optional>

namespace bridge {

// CLI 的登录会话。token 等凭证由 auth login 写入，其余命令读取后交给
// DSCC-SDK（UserAssets::SetCurrentUser）。
struct Session {
  QString user_id;
  QString user_name;
  QString display_name;
  QString avatar;  // casdoor 头像 URL，可能为空
  QString owner;   // casdoor 组织，用于按用户名检索用户 (id=owner/name)
  QString access_token;
  QString refresh_token;
  QString server_url;
  QString login_time;

  bool IsValid() const { return !user_id.isEmpty() && !access_token.isEmpty(); }
};

namespace session_store {

std::optional<Session> Load();
bool Save(const Session& session, QString* error = nullptr);
bool Clear();

}  // namespace session_store

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_SESSION_STORE_H_
