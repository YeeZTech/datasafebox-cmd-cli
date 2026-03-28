#include <locale>
#include <sstream>

#include "api_client_internal.h"
#include "utils/json_helper.h"

namespace api_client {

using internal::AssignBackendResultMeta;
using internal::CacheUserIdentity;
using internal::GetMeaningfulJsonField;
using internal::MaybeUseMockArrearsCheckResult;

Client::UserLoginResult Client::UserLogin(const std::string& code) {
  UserLoginResult result;
  result.ok = false;
  if (code.empty()) {
    result.error = "code required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{\"code\":\"" << json_helper::EscapeJsonString(code) << "\"}";

  auto resp = Request("POST", "/api/user/login/callback", ss.str());
  if (!resp.ok) {
    result.error = resp.error.empty() ? "user login failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto data_obj = json_helper::ParseJsonObject(data_it->second);
    auto token_it = data_obj.find("token");
    if (token_it != data_obj.end()) {
      result.token = token_it->second;
    }
    auto refresh_it = data_obj.find("refreshToken");
    if (refresh_it != data_obj.end()) {
      result.refresh_token = refresh_it->second;
    }
  }

  result.ok = true;
  return result;
}

Client::UserInfoResult Client::UserInfo(const std::string& token) {
  UserInfoResult result;
  result.ok = false;
  if (token.empty()) {
    result.error = "token required";
    return result;
  }

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/user/info", "{}", {}, headers, "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "user info failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it == parsed.end() || data_it->second.empty()) {
    result.error = "user info missing data";
    return result;
  }

  auto data_obj = json_helper::ParseJsonObject(data_it->second);
  result.info.auth_user_id = GetMeaningfulJsonField(data_obj, {"authUserId", "id", "casdoorId"});
  result.info.auth_user_name =
      GetMeaningfulJsonField(data_obj, {"authUserName", "name", "casdoorName"});
  result.info.display_name = GetMeaningfulJsonField(data_obj, {"displayName", "userDisplayName"});
  result.info.phone = GetMeaningfulJsonField(data_obj, {"phone"});
  result.info.email = GetMeaningfulJsonField(data_obj, {"email"});
  result.info.avatar = GetMeaningfulJsonField(data_obj, {"avatar"});
  result.info.last_signin_time = GetMeaningfulJsonField(data_obj, {"lastSigninTime"});

  result.ok = true;
  return result;
}

bool Client::CheckCurrentAccountArrears(const std::string& token, BackendResultMeta* backend_result,
                                        std::string* error) {
  AssignBackendResultMeta({}, backend_result);
  if (error) {
    error->clear();
  }

  if (token.empty()) {
    if (error) {
      *error = "token required";
    }
    return false;
  }

  bool mocked_ok = false;
  if (MaybeUseMockArrearsCheckResult(backend_result, &mocked_ok, error)) {
    return mocked_ok;
  }

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/user/arrears/overview", "", {}, headers, "");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  if (resp.ok) {
    return true;
  }

  if (error && !resp.backend_result.IsAccountArrearsBlock()) {
    if (!resp.error.empty()) {
      *error = resp.error;
    } else if (resp.http_code < 200 || resp.http_code >= 300) {
      *error = "http " + std::to_string(resp.http_code);
    } else if (resp.backend_result.result_code != 0 && resp.backend_result.result_desc.empty()) {
      *error = "业务返回码 " + std::to_string(resp.backend_result.result_code);
    } else if (resp.backend_result.result_code == 0) {
      *error = "调用 /api/user/arrears/overview 失败";
    }
  }

  return false;
}

Client::UserSearchResult Client::UserSearch(const std::string& token,
                                            const std::string& user_name) {
  UserSearchResult result;
  result.ok = false;
  if (token.empty()) {
    result.error = "token required";
    return result;
  }
  if (user_name.empty()) {
    result.error = "userName required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{\"userName\":\"" << json_helper::EscapeJsonString(user_name) << "\"}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/user/searchUserByName", ss.str(), {}, headers,
                                 "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "user search failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto data_obj = json_helper::ParseJsonObject(data_it->second);
    std::string exist = GetMeaningfulJsonField(data_obj, {"exist"});
    result.info.exist = (exist == "true" || exist == "1");
    result.info.auth_user_id = GetMeaningfulJsonField(data_obj, {"authUserId", "casdoorId", "id"});
    result.info.auth_user_name =
        GetMeaningfulJsonField(data_obj, {"authUserName", "casdoorName", "name"});
    result.info.user_display_name =
        GetMeaningfulJsonField(data_obj, {"userDisplayName", "displayName", "name"});
    if (result.info.exist) {
      CacheUserIdentity(result.info.auth_user_id, result.info.auth_user_name,
                        result.info.user_display_name);
    }
  }

  result.ok = true;
  return result;
}

}  // namespace api_client
