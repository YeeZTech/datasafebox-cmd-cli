#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_
#error "Include net/api_client.h instead of net/api_client_user.h directly."
#else
#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_USER_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_USER_H_

// User-related public declarations for api_client::Client.

struct UserLoginResult {
  bool ok;
  std::string token;
  std::string refresh_token;
  std::string error;
};

struct UserInfo {
  std::string auth_user_id;
  std::string auth_user_name;
  std::string display_name;
  std::string phone;
  std::string email;
  std::string avatar;
  std::string last_signin_time;
};

struct UserInfoResult {
  bool ok;
  UserInfo info;
  std::string error;
};

struct UserSearchInfo {
  bool exist = false;
  std::string auth_user_id;
  std::string auth_user_name;
  std::string user_display_name;
};

struct UserSearchResult {
  bool ok;
  UserSearchInfo info;
  std::string error;
};

UserLoginResult UserLogin(const std::string& code);
UserInfoResult UserInfo(const std::string& token);
UserSearchResult UserSearch(const std::string& token, const std::string& user_name);
bool CheckCurrentAccountArrears(const std::string& token,
                                BackendResultMeta* backend_result = nullptr,
                                std::string* error = nullptr);

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_USER_H_
#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_
