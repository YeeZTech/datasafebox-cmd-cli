#include "api_client.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>

#include <curl/curl.h>
#include <openssl/evp.h>

#include "api_client_internal.h"
#include "utils/json_helper.h"
#include "utils/utils.h"

#ifndef DEBUG_LOG
#define DEBUG_LOG 0
#endif

namespace api_client {

namespace internal {

std::string DebugLogPayload(const std::string& payload) { return payload.empty() ? "{}" : payload; }

void LogBackendRequest(const std::string& endpoint, const std::string& body) {
#if DEBUG_LOG
  if (!ShouldLogBackendResponse(endpoint)) {
    return;
  }
  std::cout << endpoint << " 请求: " << DebugLogPayload(body) << std::endl;
#else
  (void)endpoint;
  (void)body;
#endif
}

void LogBackendResponse(const std::string& endpoint, const std::string& body) {
#if DEBUG_LOG
  if (!ShouldLogBackendResponse(endpoint)) {
    return;
  }
  std::cout << endpoint << " 返回: " << DebugLogPayload(body) << "\n\n";
#else
  (void)endpoint;
  (void)body;
#endif
}

bool ShouldLogBackendResponse(const std::string& endpoint) {
  std::string path = endpoint;
  if (path.empty()) {
    return true;
  }
  if (path.front() != '/') {
    path = "/" + path;
  }
  return !(path == "/sync" || path.rfind("/sync/", 0) == 0 || path == "/api/sync" ||
           path.rfind("/api/sync/", 0) == 0);
}

Client::BackendResultMeta ParseBackendResultMeta(const std::string& body) {
  Client::BackendResultMeta meta;
  if (body.empty()) {
    return meta;
  }

  auto parsed = json_helper::ParseJsonObject(body);
  auto code_it = parsed.find("resultCode");
  if (code_it != parsed.end() && !code_it->second.empty()) {
    if (!utils::TryParseInt(code_it->second, &meta.result_code)) {
      meta.result_code = 0;
    }
  }

  auto desc_it = parsed.find("resultDesc");
  if (desc_it != parsed.end()) {
    meta.result_desc = desc_it->second;
  }

  return meta;
}

bool MaybeUseMockArrearsCheckResult(api_client::Client::BackendResultMeta* backend_result, bool* ok,
                                    std::string* error) {
  const char* env_code = std::getenv("DV_TEST_ARREARS_RESULT_CODE");
  if (!env_code || !*env_code) {
    return false;
  }

  if (backend_result) {
    *backend_result = {};
  }
  if (ok) {
    *ok = false;
  }
  if (error) {
    error->clear();
  }

  int result_code = 0;
  if (!utils::TryParseInt(env_code, &result_code)) {
    if (error) {
      *error = "invalid DV_TEST_ARREARS_RESULT_CODE";
    }
    return true;
  }

  std::string result_desc;
  const char* env_desc = std::getenv("DV_TEST_ARREARS_RESULT_DESC");
  if (env_desc && *env_desc) {
    result_desc = env_desc;
  } else if (result_code == 200) {
    result_desc = "请求成功";
  } else if (result_code == 602) {
    result_desc = "账号欠费停服，操作受限";
  }

  if (backend_result) {
    backend_result->result_code = result_code;
    backend_result->result_desc = result_desc;
  }
  if (ok) {
    *ok = (result_code == 200);
  }
  if (result_code != 200 && result_code != 602 && error && error->empty()) {
    *error = "mocked arrears check failed";
  }
  return true;
}

void AssignBackendResultMeta(const Client::BackendResultMeta& meta,
                             Client::BackendResultMeta* out) {
  if (out) {
    *out = meta;
  }
}

std::string GetHeaderValue(const HeaderList& headers, const std::string& key) {
  for (const auto& header : headers) {
    if (header.first == key) {
      return header.second;
    }
  }
  return "";
}

std::string ExtractApiErrorMessage(const std::string& body) {
  if (body.empty()) {
    return "";
  }

  auto parsed = json_helper::ParseJsonObject(body);
  for (const auto& key : {"msg", "message", "error"}) {
    auto it = parsed.find(key);
    if (it != parsed.end() && !it->second.empty()) {
      return it->second;
    }
  }

  auto status_it = parsed.find("status");
  if (status_it != parsed.end() && !status_it->second.empty() && status_it->second != "ok") {
    return status_it->second;
  }

  return "";
}

void LogOpenBaoUrl(const std::string& url) {
#if DEBUG_LOG
  std::cerr << "[openbao] url=" << url << std::endl;
#else
  (void)url;
#endif
}

bool LooksLikeJwt(const std::string& token) {
  return std::count(token.begin(), token.end(), '.') == 2;
}

std::string GetMeaningfulJsonField(const std::map<std::string, std::string>& obj,
                                   std::initializer_list<const char*> keys) {
  for (const char* key : keys) {
    auto it = obj.find(key);
    if (it != obj.end() && !it->second.empty() && it->second != "null") {
      return it->second;
    }
  }
  return "";
}

int ReadIntField(const std::map<std::string, std::string>& obj, const std::string& key,
                 int default_value) {
  auto it = obj.find(key);
  if (it == obj.end()) {
    return default_value;
  }
  int parsed = default_value;
  return utils::TryParseInt(it->second, &parsed) ? parsed : default_value;
}

long long ReadLongLongField(const std::map<std::string, std::string>& obj, const std::string& key,
                            long long default_value) {
  auto it = obj.find(key);
  if (it == obj.end()) {
    return default_value;
  }
  long long parsed = default_value;
  return utils::TryParseLongLong(it->second, &parsed) ? parsed : default_value;
}

void CacheUserIdentity(const std::string& auth_user_id, const std::string& auth_user_name,
                       const std::string& username, const std::string& phone,
                       const std::string& email, const std::string& avatar,
                       const std::string& last_login_time) {
  if (auth_user_id.empty()) {
    return;
  }

  Database& db = Database::GetInstance();
  if (db.LoadSession().empty()) {
    if (!db.OpenForAuthUserId(auth_user_id)) {
      return;
    }
  } else if (!db.Open()) {
    return;
  }

  User user;
  user.auth_user_id = auth_user_id;
  user.auth_user_name = auth_user_name;
  user.username = username;
  user.phone = phone;
  user.email = email;
  user.avatar = avatar;
  user.last_login_time = last_login_time;
  db.UpsertUserByAuthUserId(user);
}

bool ResolveAuthUserNameFromCache(const std::string& auth_user_id, std::string& auth_user_name) {
  auth_user_name.clear();
  if (auth_user_id.empty()) {
    return false;
  }

  Database& db = Database::GetInstance();
  if (db.LoadSession().empty()) {
    return false;
  }
  if (!db.Open()) {
    return false;
  }

  auto user = db.GetUserByAuthUserId(auth_user_id);
  if (!user || user->auth_user_name.empty()) {
    return false;
  }

  auth_user_name = user->auth_user_name;
  return true;
}

std::string Base64EncodeString(const std::string& input) {
  if (input.empty()) return "";
  if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return "";
  }

  const auto OutLen = 4 * ((input.size() + 2) / 3);
  std::string out;
  out.resize(OutLen);

  int produced = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(&out[0]),
                                 reinterpret_cast<const unsigned char*>(input.data()),
                                 static_cast<int>(input.size()));
  if (produced <= 0) {
    return "";
  }
  out.resize(static_cast<size_t>(produced));
  return out;
}

std::string Base64DecodeString(const std::string& input) {
  if (input.empty()) return "";
  if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return "";
  }

  std::string out;
  out.resize(input.size());
  int decoded = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(&out[0]),
                                reinterpret_cast<const unsigned char*>(input.data()),
                                static_cast<int>(input.size()));
  if (decoded < 0) {
    return "";
  }

  size_t padding = 0;
  if (!input.empty() && input.back() == '=') padding++;
  if (input.size() > 1 && input[input.size() - 2] == '=') padding++;
  size_t final_len = static_cast<size_t>(decoded);
  if (padding <= final_len) {
    final_len -= padding;
  }
  out.resize(final_len);
  return out;
}

std::string OpenBaoErrorFromBody(const std::string& body) {
  if (body.empty()) return "";
  auto parsed = json_helper::ParseJsonObject(body);
  auto it = parsed.find("errors");
  if (it != parsed.end() && !it->second.empty() && it->second != "[]") {
    return it->second;
  }
  it = parsed.find("error");
  if (it != parsed.end() && !it->second.empty()) {
    return it->second;
  }
  return "";
}

struct OpenBaoLoginInfo {
  std::string client_token;
  std::string entity_id;
};

bool OpenBaoLogin(const std::string& open_bao_base_url, const std::string& jwt,
                  OpenBaoLoginInfo& out, std::string& error) {
  if (open_bao_base_url.empty()) {
    error = "OPENBAO_SERVICE_URL empty";
    return false;
  }
  if (jwt.empty()) {
    error = "jwt required";
    return false;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"role\":\"casdoor-cli\","
     << "\"jwt\":\"" << json_helper::EscapeJsonString(jwt) << "\""
     << "}";

  const std::string Url = open_bao_base_url + "/v1/auth/jwt/login";
  LogOpenBaoUrl(Url);
  RawHttpRequest request;
  request.method = "POST";
  request.url = Url;
  request.body = ss.str();
  request.content_type = "application/json";
  auto resp = ExecuteHttpRequest(request);
  if (!resp.ok) {
    auto err = OpenBaoErrorFromBody(resp.body);
    if (!err.empty()) {
      error = "openbao jwt login failed: " + err;
    } else if (!resp.error.empty()) {
      error = "openbao jwt login failed: " + resp.error;
    } else {
      error = "openbao jwt login failed (http " + std::to_string(resp.http_code) + ")";
    }
    return false;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto auth_it = parsed.find("auth");
  if (auth_it == parsed.end() || auth_it->second.empty()) {
    error = "openbao jwt login missing auth";
    return false;
  }
  auto auth_obj = json_helper::ParseJsonObject(auth_it->second);
  auto token_it = auth_obj.find("client_token");
  auto entity_it = auth_obj.find("entity_id");
  if (token_it == auth_obj.end() || token_it->second.empty()) {
    error = "openbao jwt login missing client_token";
    return false;
  }
  if (entity_it == auth_obj.end() || entity_it->second.empty()) {
    error = "openbao jwt login missing entity_id";
    return false;
  }
  out.client_token = token_it->second;
  out.entity_id = entity_it->second;
  return true;
}

bool OpenBaoEnsureTransitKey(const std::string& open_bao_base_url, const std::string& bao_token,
                             const std::string& entity_id, std::string& error) {
  if (open_bao_base_url.empty() || bao_token.empty() || entity_id.empty()) {
    error = "openbao baseUrl/token/entityId required";
    return false;
  }

  const std::string KeyName = "user-" + entity_id;
  const std::string KeyUrl = open_bao_base_url + "/v1/transit/keys/" + KeyName;
  std::vector<std::pair<std::string, std::string>> headers = {{"X-Vault-Token", bao_token}};

  LogOpenBaoUrl(KeyUrl);
  RawHttpRequest read_request;
  read_request.method = "GET";
  read_request.url = KeyUrl;
  read_request.headers = headers;
  read_request.content_type = "application/json";
  auto read_resp = ExecuteHttpRequest(read_request);
  if (read_resp.ok) {
    return true;
  }
  if (read_resp.http_code != 404) {
    auto err = OpenBaoErrorFromBody(read_resp.body);
    if (!err.empty()) {
      error = "openbao transit key read failed: " + err;
    } else if (!read_resp.error.empty()) {
      error = "openbao transit key read failed: " + read_resp.error;
    } else {
      error = "openbao transit key read failed (http " + std::to_string(read_resp.http_code) + ")";
    }
    return false;
  }

  LogOpenBaoUrl(KeyUrl);
  RawHttpRequest create_request;
  create_request.method = "POST";
  create_request.url = KeyUrl;
  create_request.body = "{}";
  create_request.headers = headers;
  create_request.content_type = "application/json";
  auto create_resp = ExecuteHttpRequest(create_request);
  if (create_resp.ok) {
    return true;
  }

  auto err = OpenBaoErrorFromBody(create_resp.body);
  if (!err.empty()) {
    error = "openbao transit key create failed: " + err;
  } else if (!create_resp.error.empty()) {
    error = "openbao transit key create failed: " + create_resp.error;
  } else {
    error =
        "openbao transit key create failed (http " + std::to_string(create_resp.http_code) + ")";
  }
  return false;
}

bool OpenBaoTransitEncrypt(const std::string& open_bao_base_url, const std::string& bao_token,
                           const std::string& entity_id, const std::string& plaintext,
                           std::string& ciphertext_out, std::string& error) {
  if (open_bao_base_url.empty() || bao_token.empty() || entity_id.empty()) {
    error = "openbao baseUrl/token/entityId required";
    return false;
  }
  if (plaintext.empty()) {
    error = "plaintext empty";
    return false;
  }

  std::string b64 = Base64EncodeString(plaintext);
  if (b64.empty()) {
    error = "base64 encode failed";
    return false;
  }

  const std::string KeyName = "user-" + entity_id;
  const std::string EncryptUrl = open_bao_base_url + "/v1/transit/encrypt/" + KeyName;
  std::vector<std::pair<std::string, std::string>> headers = {{"X-Vault-Token", bao_token}};

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"plaintext\":\"" << b64 << "\""
     << "}";

  LogOpenBaoUrl(EncryptUrl);
  RawHttpRequest encrypt_request;
  encrypt_request.method = "POST";
  encrypt_request.url = EncryptUrl;
  encrypt_request.body = ss.str();
  encrypt_request.headers = headers;
  encrypt_request.content_type = "application/json";
  auto resp = ExecuteHttpRequest(encrypt_request);
  if (!resp.ok) {
    auto err = OpenBaoErrorFromBody(resp.body);
    if (!err.empty()) {
      error = "openbao transit encrypt failed: " + err;
    } else if (!resp.error.empty()) {
      error = "openbao transit encrypt failed: " + resp.error;
    } else {
      error = "openbao transit encrypt failed (http " + std::to_string(resp.http_code) + ")";
    }
    return false;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it == parsed.end() || data_it->second.empty()) {
    error = "openbao transit encrypt missing data";
    return false;
  }
  auto data_obj = json_helper::ParseJsonObject(data_it->second);
  auto ct_it = data_obj.find("ciphertext");
  if (ct_it == data_obj.end() || ct_it->second.empty()) {
    error = "openbao transit encrypt missing ciphertext";
    return false;
  }

  ciphertext_out = ct_it->second;
  return true;
}

bool OpenBaoTransitDecrypt(const std::string& open_bao_base_url, const std::string& bao_token,
                           const std::string& entity_id, const std::string& ciphertext,
                           std::string& plaintext_out, std::string& error) {
  if (open_bao_base_url.empty() || bao_token.empty() || entity_id.empty()) {
    error = "openbao baseUrl/token/entityId required";
    return false;
  }
  if (ciphertext.empty()) {
    error = "ciphertext empty";
    return false;
  }

  const std::string KeyName = "user-" + entity_id;
  const std::string DecryptUrl = open_bao_base_url + "/v1/transit/decrypt/" + KeyName;
  std::vector<std::pair<std::string, std::string>> headers = {{"X-Vault-Token", bao_token}};

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"ciphertext\":\"" << json_helper::EscapeJsonString(ciphertext) << "\""
     << "}";

  LogOpenBaoUrl(DecryptUrl);
  RawHttpRequest decrypt_request;
  decrypt_request.method = "POST";
  decrypt_request.url = DecryptUrl;
  decrypt_request.body = ss.str();
  decrypt_request.headers = headers;
  decrypt_request.content_type = "application/json";
  auto resp = ExecuteHttpRequest(decrypt_request);
  if (!resp.ok) {
    auto err = OpenBaoErrorFromBody(resp.body);
    if (!err.empty()) {
      error = "openbao transit decrypt failed: " + err;
    } else if (!resp.error.empty()) {
      error = "openbao transit decrypt failed: " + resp.error;
    } else {
      error = "openbao transit decrypt failed (http " + std::to_string(resp.http_code) + ")";
    }
    return false;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it == parsed.end() || data_it->second.empty()) {
    error = "openbao transit decrypt missing data";
    return false;
  }
  auto data_obj = json_helper::ParseJsonObject(data_it->second);
  auto pt_it = data_obj.find("plaintext");
  if (pt_it == data_obj.end() || pt_it->second.empty()) {
    error = "openbao transit decrypt missing plaintext";
    return false;
  }

  plaintext_out = Base64DecodeString(pt_it->second);
  if (plaintext_out.empty()) {
    error = "openbao transit decrypt base64 decode failed";
    return false;
  }
  return true;
}

bool ResolveOpenBaoSession(const std::string& token, std::string& open_bao_base_url,
                           OpenBaoLoginInfo& login_info, std::string& error) {
  error.clear();
  open_bao_base_url = TrimTrailingSlashes(OPENBAO_SERVICE_URL);
  if (open_bao_base_url.empty()) {
    error = "OPENBAO_SERVICE_URL empty";
    return false;
  }

  std::string open_bao_jwt;
  const char* env_jwt = std::getenv("DV_OPENBAO_JWT");
  if (!env_jwt || !*env_jwt) {
    env_jwt = std::getenv("CASDOOR_ID_TOKEN");
  }
  if (env_jwt && *env_jwt) {
    open_bao_jwt = env_jwt;
  } else {
    open_bao_jwt = token;
  }

  if (!LooksLikeJwt(open_bao_jwt)) {
    error =
        "openbao jwt missing/invalid (expected Casdoor id_token JWT). Set env "
        "DV_OPENBAO_JWT (or CASDOOR_ID_TOKEN).";
    return false;
  }

  if (!OpenBaoLogin(open_bao_base_url, open_bao_jwt, login_info, error)) {
    if (error.empty()) {
      error = "openbao login failed";
    }
    return false;
  }

  return true;
}

}  // namespace internal

using internal::AssignBackendResultMeta;
using internal::CacheUserIdentity;
using internal::ExtractApiErrorMessage;
using internal::GetHeaderValue;
using internal::GetMeaningfulJsonField;
using internal::LogBackendRequest;
using internal::LogBackendResponse;
using internal::MaybeUseMockArrearsCheckResult;
using internal::OpenBaoEnsureTransitKey;
using internal::OpenBaoLoginInfo;
using internal::OpenBaoTransitDecrypt;
using internal::OpenBaoTransitEncrypt;
using internal::ParseBackendResultMeta;
using internal::ReadIntField;
using internal::ReadLongLongField;
using internal::ResolveAuthUserNameFromCache;
using internal::ResolveOpenBaoSession;
using internal::ShouldLogBackendResponse;

Client& Client::Instance() {
  static Client client;
  return client;
}

Client::Client() : base_url_(DOMAIN_MGR_SERVICE_URL), enabled_(ENABLE_BACKEND_API != 0) {
  curl_global_init(CURL_GLOBAL_DEFAULT);
  const char* env_base_url = std::getenv("DV_TEST_DOMAIN_MGR_SERVICE_URL");
  if (env_base_url && *env_base_url) {
    base_url_ = env_base_url;
  }
  base_url_ = internal::TrimTrailingSlashes(base_url_);
}

bool Client::Enabled() const { return enabled_ && !base_url_.empty(); }

const std::string& Client::BaseUrl() const { return base_url_; }

bool Client::OpenBaoEncryptText(const std::string& token, const std::string& plaintext,
                                std::string& ciphertext, std::string& error) {
  ciphertext.clear();
  error.clear();

  std::string open_bao_base_url;
  OpenBaoLoginInfo login_info;
  if (!ResolveOpenBaoSession(token, open_bao_base_url, login_info, error)) {
    return false;
  }
  if (!OpenBaoEnsureTransitKey(open_bao_base_url, login_info.client_token, login_info.entity_id,
                               error)) {
    if (error.empty()) {
      error = "openbao transit key ensure failed";
    }
    return false;
  }
  if (!OpenBaoTransitEncrypt(open_bao_base_url, login_info.client_token, login_info.entity_id,
                             plaintext, ciphertext, error)) {
    if (error.empty()) {
      error = "openbao transit encrypt failed";
    }
    return false;
  }
  return true;
}

bool Client::OpenBaoDecryptText(const std::string& token, const std::string& ciphertext,
                                std::string& plaintext, std::string& error) {
  plaintext.clear();
  error.clear();

  std::string open_bao_base_url;
  OpenBaoLoginInfo login_info;
  if (!ResolveOpenBaoSession(token, open_bao_base_url, login_info, error)) {
    return false;
  }
  if (!OpenBaoTransitDecrypt(open_bao_base_url, login_info.client_token, login_info.entity_id,
                             ciphertext, plaintext, error)) {
    if (error.empty()) {
      error = "openbao transit decrypt failed";
    }
    return false;
  }
  return true;
}

Client::ApiResponse Client::Request(const std::string& method, const std::string& endpoint,
                                    const std::string& body,
                                    const std::vector<std::pair<std::string, std::string>>& query) {
  return RequestWithHeaders(method, endpoint, body, query, {}, "application/json");
}

Client::ApiResponse Client::RequestWithHeaders(
    const std::string& method, const std::string& endpoint, const std::string& body,
    const std::vector<std::pair<std::string, std::string>>& query,
    const std::vector<std::pair<std::string, std::string>>& extra_headers,
    const std::string& content_type) {
  ApiResponse resp;
  if (method == "POST" && endpoint == "/api/user/info") {
    LogBackendRequest(endpoint, body);
    resp = HandleLocalUserInfoRequest(extra_headers);
    LogBackendResponse(endpoint, resp.body);
    return resp;
  }
  if (method == "POST" && endpoint == "/api/user/searchUserByName") {
    LogBackendRequest(endpoint, body);
    resp = HandleLocalUserSearchRequest(body, extra_headers);
    LogBackendResponse(endpoint, resp.body);
    return resp;
  }

  if (!Enabled()) {
    resp.error = "backend disabled";
    return resp;
  }

  std::string url = BuildUrl(endpoint, query);
  if (url.empty()) {
    resp.error = "url build failed";
    return resp;
  }
  LogBackendRequest(endpoint, body);
  internal::RawHttpRequest request;
  request.method = method;
  request.url = url;
  request.body = body;
  request.headers = extra_headers;
  request.content_type = content_type;
  internal::RawHttpResponse raw_response = internal::ExecuteHttpRequest(request);
  resp.http_code = raw_response.http_code;
  resp.body = raw_response.body;
  resp.error = raw_response.error;

  LogBackendResponse(endpoint, resp.body);

  resp.backend_result = ParseBackendResultMeta(resp.body);
  resp.ok = IsResponseSuccess(resp);
  return resp;
}

Client::ApiResponse Client::HandleLocalUserInfoRequest(
    const std::vector<std::pair<std::string, std::string>>& headers) {
  ApiResponse resp;

  const std::string token = GetHeaderValue(headers, "token");
  if (token.empty()) {
    resp.error = "token required";
    return resp;
  }

  const std::string sso_base_url = internal::TrimTrailingSlashes(DIANSHU_SSO_SERVICE_URL);
  if (sso_base_url.empty()) {
    resp.error = "DIANSHU_SSO_SERVICE_URL empty";
    return resp;
  }

  std::vector<std::pair<std::string, std::string>> request_headers;
  request_headers.push_back({"Authorization", "Bearer " + token});
  internal::RawHttpRequest request;
  request.method = "GET";
  request.url = sso_base_url + "/api/get-account";
  request.headers = request_headers;
  internal::RawHttpResponse sso_resp = internal::ExecuteHttpRequest(request);
  if (!sso_resp.ok) {
    auto api_error = ExtractApiErrorMessage(sso_resp.body);
    if (!api_error.empty()) {
      resp.error = "casdoor get-account failed: " + api_error;
    } else if (!sso_resp.error.empty()) {
      resp.error = "casdoor get-account failed: " + sso_resp.error;
    } else {
      resp.error = "casdoor get-account failed (http " + std::to_string(sso_resp.http_code) + ")";
    }
    resp.http_code = sso_resp.http_code;
    return resp;
  }

  auto parsed = json_helper::ParseJsonObject(sso_resp.body);
  auto status_it = parsed.find("status");
  if (status_it != parsed.end() && !status_it->second.empty() && status_it->second != "ok") {
    auto api_error = ExtractApiErrorMessage(sso_resp.body);
    resp.error = api_error.empty() ? "casdoor get-account failed"
                                   : ("casdoor get-account failed: " + api_error);
    resp.http_code = sso_resp.http_code;
    return resp;
  }

  auto data_it = parsed.find("data");
  if (data_it == parsed.end() || data_it->second.empty()) {
    resp.error = "casdoor get-account missing data";
    resp.http_code = sso_resp.http_code;
    return resp;
  }

  std::stringstream body_ss;
  body_ss.imbue(std::locale::classic());
  body_ss << "{"
          << "\"resultCode\":200,"
          << "\"resultDesc\":\"success\","
          << "\"data\":" << data_it->second << "}";

  resp.http_code = sso_resp.http_code;
  resp.body = body_ss.str();
  resp.backend_result.result_code = 200;
  resp.backend_result.result_desc = "success";
  resp.ok = true;
  return resp;
}

Client::ApiResponse Client::HandleLocalUserSearchRequest(
    const std::string& body, const std::vector<std::pair<std::string, std::string>>& headers) {
  ApiResponse resp;

  const std::string token = GetHeaderValue(headers, "token");
  if (token.empty()) {
    resp.error = "token required";
    return resp;
  }

  auto request_obj = json_helper::ParseJsonObject(body);
  auto user_name_it = request_obj.find("userName");
  if (user_name_it == request_obj.end() || user_name_it->second.empty()) {
    resp.error = "userName required";
    return resp;
  }
  const std::string user_name = user_name_it->second;

  const std::string sso_base_url = internal::TrimTrailingSlashes(DIANSHU_SSO_SERVICE_URL);
  if (sso_base_url.empty()) {
    resp.error = "DIANSHU_SSO_SERVICE_URL empty";
    return resp;
  }

  const std::string client_id = CASDOOR_CLIENT_ID;
  if (client_id.empty()) {
    resp.error = "CASDOOR_CLIENT_ID empty";
    return resp;
  }

  const std::string client_secret = CASDOOR_CLIENT_SECRET;
  if (client_secret.empty()) {
    resp.error = "CASDOOR_CLIENT_SECRET empty";
    return resp;
  }

  const std::string organization_name = CASDOOR_ORGANIZATION_NAME;
  if (organization_name.empty()) {
    resp.error = "CASDOOR_ORGANIZATION_NAME empty";
    return resp;
  }

  std::string url;
  std::string url_error;
  const std::string user_id = organization_name + "/" + user_name;
  if (!internal::BuildUrlWithQuery(
          sso_base_url, "/api/get-user",
          {{"id", user_id}, {"clientId", client_id}, {"clientSecret", client_secret}}, &url,
          &url_error)) {
    resp.error = url_error.empty() ? "casdoor get-user url build failed" : url_error;
    return resp;
  }

  std::vector<std::pair<std::string, std::string>> request_headers;
  request_headers.push_back({"Authorization", "Bearer " + token});
  internal::RawHttpRequest request;
  request.method = "GET";
  request.url = url;
  request.headers = request_headers;
  internal::RawHttpResponse sso_resp = internal::ExecuteHttpRequest(request);
  if (!sso_resp.ok) {
    auto api_error = ExtractApiErrorMessage(sso_resp.body);
    if (!api_error.empty()) {
      resp.error = "casdoor get-user failed: " + api_error;
    } else if (!sso_resp.error.empty()) {
      resp.error = "casdoor get-user failed: " + sso_resp.error;
    } else {
      resp.error = "casdoor get-user failed (http " + std::to_string(sso_resp.http_code) + ")";
    }
    resp.http_code = sso_resp.http_code;
    return resp;
  }

  auto parsed = json_helper::ParseJsonObject(sso_resp.body);
  auto status_it = parsed.find("status");
  if (status_it != parsed.end() && !status_it->second.empty() && status_it->second != "ok") {
    auto api_error = ExtractApiErrorMessage(sso_resp.body);
    resp.error =
        api_error.empty() ? "casdoor get-user failed" : ("casdoor get-user failed: " + api_error);
    resp.http_code = sso_resp.http_code;
    return resp;
  }

  auto data_it = parsed.find("data");
  if (data_it == parsed.end() || data_it->second.empty() || data_it->second == "null") {
    std::stringstream body_ss;
    body_ss.imbue(std::locale::classic());
    body_ss << "{"
            << "\"resultCode\":200,"
            << "\"resultDesc\":\"success\","
            << "\"data\":{"
            << "\"exist\":false"
            << "}}";

    resp.http_code = sso_resp.http_code;
    resp.body = body_ss.str();
    resp.backend_result.result_code = 200;
    resp.backend_result.result_desc = "success";
    resp.ok = true;
    return resp;
  }

  auto data_obj = json_helper::ParseJsonObject(data_it->second);
  auto get_field = [&data_obj](const std::string& key) -> std::string {
    auto it = data_obj.find(key);
    return it != data_obj.end() ? it->second : "";
  };

  const std::string casdoor_id = get_field("id");
  const std::string casdoor_name = get_field("name");
  const std::string display_name = get_field("displayName");
  if (casdoor_id.empty() || casdoor_name.empty()) {
    resp.error = "casdoor get-user missing data";
    resp.http_code = sso_resp.http_code;
    return resp;
  }

  std::stringstream body_ss;
  body_ss.imbue(std::locale::classic());
  body_ss << "{"
          << "\"resultCode\":200,"
          << "\"resultDesc\":\"success\","
          << "\"data\":{"
          << "\"exist\":true,"
          << "\"authUserId\":\"" << json_helper::EscapeJsonString(casdoor_id) << "\","
          << "\"authUserName\":\"" << json_helper::EscapeJsonString(casdoor_name) << "\"";
  if (!display_name.empty()) {
    body_ss << ",\"userDisplayName\":\"" << json_helper::EscapeJsonString(display_name) << "\"";
  }
  body_ss << "}}";

  resp.http_code = sso_resp.http_code;
  resp.body = body_ss.str();
  resp.backend_result.result_code = 200;
  resp.backend_result.result_desc = "success";
  resp.ok = true;
  return resp;
}

bool Client::IsResponseSuccess(const ApiResponse& response) const {
  if (response.http_code < 200 || response.http_code >= 300) {
    return false;
  }
  if (response.body.empty()) {
    return true;
  }
  if (response.backend_result.result_code == 0) {
    return false;
  }
  return response.backend_result.result_code == 200;
}

std::string Client::BuildUrl(const std::string& endpoint,
                             const std::vector<std::pair<std::string, std::string>>& query) const {
  std::string url;
  std::string error;
  if (!internal::BuildUrlWithQuery(base_url_, endpoint, query, &url, &error)) {
    return "";
  }
  return url;
}

}  // namespace api_client
