#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_CASDOOR_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_CASDOOR_CLIENT_H_

#include <QString>

namespace bridge {

// Casdoor 用户侧接口的同步封装，职责与桌面端 CasdoorHelper 对齐：
//   - ResolveAccount: 登录后解析当前用户，优先读取 token 内的 JWT claims，
//     claims 不完整时回退 casdoor GET /api/get-account。
//   - SearchUser: 按用户名在本组织内检索用户，casdoor GET /api/get-user。
// 登录换 token、欠费检查等认证侧后端接口仍走 BackendClient。
class CasdoorClient {
 public:
  struct AccountResult {
    bool ok = false;
    QString error;
    QString auth_user_id;
    QString auth_user_name;
    QString display_name;
    QString owner;  // casdoor 组织；检索用户时用于拼 id=owner/name
    QString phone;
    QString email;
    QString avatar;  // 头像 URL，可能为空（casdoor 默认用户无头像）
  };

  struct UserSearchResult {
    bool ok = false;  // 请求完成且响应可判定（找到或明确未找到）
    QString error;
    bool exist = false;  // 是否找到用户
    QString auth_user_id;
    QString auth_user_name;
    QString display_name;
  };

  explicit CasdoorClient(const QString& casdoor_base_url);

  bool Enabled() const { return !base_url_.isEmpty(); }

  // 登录后解析当前用户信息（含 owner）。等价于桌面端 onBackendLoginFinished 的
  // “先 JWT claims，不足再 /api/get-account” 逻辑。
  AccountResult ResolveAccount(const QString& token) const;

  // 按用户名检索用户，等价于桌面端 CasdoorHelper::searchUser。
  UserSearchResult SearchUser(const QString& owner, const QString& user_name,
                              const QString& token) const;

 private:
  AccountResult FetchAccount(const QString& token) const;  // GET /api/get-account

  QString base_url_;
};

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_CASDOOR_CLIENT_H_
