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

#include "utils/json_helper.h"

namespace api_client {

namespace {
size_t WriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
  if (!userdata || !ptr) {
    return 0;
  }
  std::string* out = static_cast<std::string*>(userdata);
  out->append(ptr, size * nmemb);
  return size * nmemb;
}

std::string TrimSlashes(const std::string& input) {
  std::string out = input;
  while (!out.empty() && out.back() == '/') {
    out.pop_back();
  }
  return out;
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
    try {
      meta.result_code = std::stoi(code_it->second);
    } catch (...) {
      meta.result_code = 0;
    }
  }

  auto desc_it = parsed.find("resultDesc");
  if (desc_it != parsed.end()) {
    meta.result_desc = desc_it->second;
  }

  return meta;
}

bool MaybeUseMockArrearsCheckResult(api_client::Client::BackendResultMeta* backend_result,
                                    bool* ok, std::string* error) {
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
  try {
    result_code = std::stoi(env_code);
  } catch (...) {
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

std::string GetHeaderValue(const std::vector<std::pair<std::string, std::string>>& headers,
                           const std::string& key) {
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

std::string BuildUrlWithQuery(const std::string& base_url, const std::string& endpoint,
                              const std::vector<std::pair<std::string, std::string>>& query,
                              std::string& error) {
  error.clear();

  std::string path = endpoint;
  if (!path.empty() && path.front() != '/') {
    path = "/" + path;
  }

  std::string url = TrimSlashes(base_url) + path;
  if (query.empty()) {
    return url;
  }

  CURL* curl = curl_easy_init();
  if (!curl) {
    error = "curl init failed";
    return "";
  }

  url += "?";
  for (size_t i = 0; i < query.size(); ++i) {
    if (i > 0) url += "&";
    char* key_escaped = curl_easy_escape(curl, query[i].first.c_str(), 0);
    char* value_escaped = curl_easy_escape(curl, query[i].second.c_str(), 0);
    if (key_escaped) {
      url += key_escaped;
      curl_free(key_escaped);
    }
    url += "=";
    if (value_escaped) {
      url += value_escaped;
      curl_free(value_escaped);
    }
  }

  curl_easy_cleanup(curl);
  return url;
}

struct SimpleHttpResponse {
  bool ok = false;
  long http_code = 0;
  std::string body;
  std::string error;
};

SimpleHttpResponse SimpleRequest(
    const std::string& method, const std::string& url, const std::string& body,
    const std::vector<std::pair<std::string, std::string>>& extra_headers,
    const std::string& content_type) {
  SimpleHttpResponse resp;

  CURL* curl = curl_easy_init();
  if (!curl) {
    resp.error = "curl init failed";
    return resp;
  }

  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);

  struct curl_slist* curl_headers = nullptr;
  curl_headers = curl_slist_append(curl_headers, "Accept: application/json");
  if (!content_type.empty()) {
    curl_headers = curl_slist_append(curl_headers, ("Content-Type: " + content_type).c_str());
  }
  for (const auto& header : extra_headers) {
    if (header.first.empty()) continue;
    curl_headers = curl_slist_append(curl_headers, (header.first + ": " + header.second).c_str());
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, curl_headers);

  if (method == "POST") {
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
  } else if (method == "PUT") {
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
    if (!body.empty()) {
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    }
  } else {
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
  }

  CURLcode code = curl_easy_perform(curl);
  if (code != CURLE_OK) {
    resp.error = curl_easy_strerror(code);
  }

  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.http_code);

  curl_slist_free_all(curl_headers);
  curl_easy_cleanup(curl);

  resp.ok = resp.error.empty() && resp.http_code >= 200 && resp.http_code < 300;
  return resp;
}

void LogOpenBaoUrl(const std::string& url) { std::cerr << "[openbao] url=" << url << std::endl; }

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

void CacheUserIdentity(const std::string& auth_user_id, const std::string& auth_user_name,
                       const std::string& username = "", const std::string& phone = "",
                       const std::string& email = "", const std::string& avatar = "",
                       const std::string& last_login_time = "") {
  if (auth_user_id.empty()) {
    return;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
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
  auto resp = SimpleRequest("POST", Url, ss.str(), {}, "application/json");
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
  auto read_resp = SimpleRequest("GET", KeyUrl, "", headers, "application/json");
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
  auto create_resp = SimpleRequest("POST", KeyUrl, "{}", headers, "application/json");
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
  auto resp = SimpleRequest("POST", EncryptUrl, ss.str(), headers, "application/json");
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
  auto resp = SimpleRequest("POST", DecryptUrl, ss.str(), headers, "application/json");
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
  open_bao_base_url = TrimSlashes(OPENBAO_SERVICE_URL);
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

}  // namespace

Client& Client::Instance() {
  static Client client;
  return client;
}

Client::Client() : base_url_(DOMAIN_MGR_SERVICE_URL), enabled_(ENABLE_BACKEND_API != 0) {
  curl_global_init(CURL_GLOBAL_DEFAULT);
  base_url_ = TrimSlashes(base_url_);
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
    if (ShouldLogBackendResponse(endpoint)) {
      std::cout << endpoint << " 请求: " << (body.empty() ? "{}" : body) << std::endl;
    }
    resp = HandleLocalUserInfoRequest(extra_headers);
    if (ShouldLogBackendResponse(endpoint)) {
      std::cout << endpoint << " 返回: " << (resp.body.empty() ? "{}" : resp.body) << "\n\n";
    }
    return resp;
  }
  if (method == "POST" && endpoint == "/api/user/searchUserByName") {
    if (ShouldLogBackendResponse(endpoint)) {
      std::cout << endpoint << " 请求: " << (body.empty() ? "{}" : body) << std::endl;
    }
    resp = HandleLocalUserSearchRequest(body, extra_headers);
    if (ShouldLogBackendResponse(endpoint)) {
      std::cout << endpoint << " 返回: " << (resp.body.empty() ? "{}" : resp.body) << "\n\n";
    }
    return resp;
  }

  if (!Enabled()) {
    resp.error = "backend disabled";
    return resp;
  }

  CURL* curl = curl_easy_init();
  if (!curl) {
    resp.error = "curl init failed";
    return resp;
  }

  std::string url = BuildUrl(endpoint, query, curl);
  if (ShouldLogBackendResponse(endpoint)) {
    std::cout << endpoint << " 请求: " << (body.empty() ? "{}" : body) << std::endl;
  }
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);

  struct curl_slist* curl_headers = nullptr;
  curl_headers = curl_slist_append(curl_headers, "Accept: application/json");
  if (!content_type.empty()) {
    curl_headers = curl_slist_append(curl_headers, ("Content-Type: " + content_type).c_str());
  }
  for (const auto& header : extra_headers) {
    if (header.first.empty()) continue;
    curl_headers = curl_slist_append(curl_headers, (header.first + ": " + header.second).c_str());
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, curl_headers);

  if (method == "POST") {
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
  } else if (method == "PUT") {
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
    if (!body.empty()) {
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    }
  } else {
    // For DELETE/GET without body
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
  }

  CURLcode code = curl_easy_perform(curl);
  if (code != CURLE_OK) {
    resp.error = curl_easy_strerror(code);
  }

  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.http_code);

  curl_slist_free_all(curl_headers);
  curl_easy_cleanup(curl);

  if (ShouldLogBackendResponse(endpoint)) {
    std::cout << endpoint << " 返回: " << (resp.body.empty() ? "{}" : resp.body) << "\n\n";
  }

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

  const std::string sso_base_url = TrimSlashes(DIANSHU_SSO_SERVICE_URL);
  if (sso_base_url.empty()) {
    resp.error = "DIANSHU_SSO_SERVICE_URL empty";
    return resp;
  }

  std::vector<std::pair<std::string, std::string>> request_headers;
  request_headers.push_back({"Authorization", "Bearer " + token});
  auto sso_resp =
      SimpleRequest("GET", sso_base_url + "/api/get-account", "", request_headers, "");
  if (!sso_resp.ok) {
    auto api_error = ExtractApiErrorMessage(sso_resp.body);
    if (!api_error.empty()) {
      resp.error = "casdoor get-account failed: " + api_error;
    } else if (!sso_resp.error.empty()) {
      resp.error = "casdoor get-account failed: " + sso_resp.error;
    } else {
      resp.error =
          "casdoor get-account failed (http " + std::to_string(sso_resp.http_code) + ")";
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
    const std::string& body,
    const std::vector<std::pair<std::string, std::string>>& headers) {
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

  const std::string sso_base_url = TrimSlashes(DIANSHU_SSO_SERVICE_URL);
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

  std::string url_error;
  const std::string user_id = organization_name + "/" + user_name;
  const std::string url = BuildUrlWithQuery(
      sso_base_url, "/api/get-user",
      {{"id", user_id}, {"clientId", client_id}, {"clientSecret", client_secret}}, url_error);
  if (url.empty()) {
    resp.error = url_error.empty() ? "casdoor get-user url build failed" : url_error;
    return resp;
  }

  std::vector<std::pair<std::string, std::string>> request_headers;
  request_headers.push_back({"Authorization", "Bearer " + token});
  auto sso_resp = SimpleRequest("GET", url, "", request_headers, "");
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
    resp.error = api_error.empty() ? "casdoor get-user failed"
                                   : ("casdoor get-user failed: " + api_error);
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
                             const std::vector<std::pair<std::string, std::string>>& query,
                             void* curl_handle) const {
  std::string path = endpoint;
  if (!path.empty() && path.front() != '/') {
    path = "/" + path;
  }
  std::string url = base_url_ + path;
  if (!query.empty() && curl_handle) {
    url += "?";
    for (size_t i = 0; i < query.size(); ++i) {
      if (i > 0) url += "&";
      char* key_escaped =
          curl_easy_escape(static_cast<CURL*>(curl_handle), query[i].first.c_str(), 0);
      char* val_escaped =
          curl_easy_escape(static_cast<CURL*>(curl_handle), query[i].second.c_str(), 0);
      if (key_escaped) {
        url += key_escaped;
        curl_free(key_escaped);
      }
      url += "=";
      if (val_escaped) {
        url += val_escaped;
        curl_free(val_escaped);
      }
    }
  }
  return url;
}

Client::DomainCreateResult Client::CreateDomain(const Domain& domain,
                                                const std::vector<VisibleUser>& users,
                                                const std::string& token,
                                                const std::string& encrypted_domain_private_key) {
  DomainCreateResult result;
  result.ok = false;

  if (token.empty()) {
    result.error = "token required";
    return result;
  }

  if (encrypted_domain_private_key.empty()) {
    result.error = "encrypted domain privateKey required";
    return result;
  }

  int pay_type = 0;
  if (domain.payer == "创建者") {
    pay_type = 1;
  } else if (domain.payer == "使用者") {
    pay_type = 2;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{";
  bool first = true;
  auto add_field = [&](const std::string& key, const std::string& value) {
    if (value.empty()) return;
    if (!first) ss << ",";
    ss << "\"" << key << "\":\"" << json_helper::EscapeJsonString(value) << "\"";
    first = false;
  };
  auto add_number = [&](const std::string& key, long long value) {
    if (!first) ss << ",";
    ss << "\"" << key << "\":" << value;
    first = false;
  };

  add_field("domainName", domain.name);
  add_field("domainPubKey", domain.public_key);
  add_field("domainPriKey", encrypted_domain_private_key);
  add_field("remarks", domain.description);
  add_number("payType", pay_type);

  if (!users.empty()) {
    if (!first) ss << ",";
    ss << "\"visibleNames\":[";
    for (size_t i = 0; i < users.size(); ++i) {
      if (i > 0) ss << ",";
      std::string auth_user_name;
      if (!ResolveAuthUserNameFromCache(users[i].auth_user_id, auth_user_name)) {
        result.error = "authUserName cache missing for authUserId: " + users[i].auth_user_id;
        return result;
      }
      ss << "{"
         << "\"authUserId\":\"" << json_helper::EscapeJsonString(users[i].auth_user_id) << "\","
         << "\"authUserName\":\"" << json_helper::EscapeJsonString(auth_user_name) << "\""
         << "}";
    }
    ss << "]";
    first = false;
  }

  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/domain/create", ss.str(), {}, headers, "application/json");
  result.backend_result = resp.backend_result;
  if (!resp.ok) {
    result.error = resp.error.empty() ? "domain create failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto data_obj = json_helper::ParseJsonObject(data_it->second);
    auto code_it = data_obj.find("domainCode");
    if (code_it != data_obj.end()) {
      result.domain_code = code_it->second;
    }
  }

  result.ok = true;
  return result;
}

Client::DomainListResult Client::ListDomains(const std::string& token, int page_no, int page_size,
                                             int creator_type) {
  DomainListResult result;
  result.ok = false;
  if (token.empty()) {
    result.error = "token required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"pageSize\":" << page_size << ","
     << "\"pageNo\":" << page_no;
  if (creator_type > 0) {
    ss << ",\"creatorType\":" << creator_type;
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/domain/list", ss.str(), {}, headers, "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "domain list failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto arr = json_helper::ParseJsonArray(data_it->second);
    for (const auto& item : arr) {
      DomainListItem row;
      auto code_it = item.find("domainCode");
      if (code_it != item.end()) row.domain_code = code_it->second;
      auto name_it = item.find("domainName");
      if (name_it != item.end()) row.domain_name = name_it->second;
      auto pub_key_it = item.find("domainPubKey");
      if (pub_key_it != item.end()) row.domain_public_key = pub_key_it->second;
      auto status_it = item.find("domainStatus");
      if (status_it != item.end() && !status_it->second.empty()) {
        try {
          row.domain_status = std::stoi(status_it->second);
        } catch (...) {
          row.domain_status = -1;
        }
      }
      auto audit_it = item.find("auditCount");
      if (audit_it != item.end() && !audit_it->second.empty()) {
        try {
          row.audit_count = std::stoi(audit_it->second);
        } catch (...) {
          row.audit_count = 0;
        }
      }
      result.domains.push_back(row);
    }
  }

  result.ok = true;
  return result;
}

Client::DomainDetailResult Client::DetailDomainInfo(const std::string& token,
                                                    const std::string& domain_code) {
  DomainDetailResult result;
  if (token.empty() || domain_code.empty()) {
    result.error = "token/domainCode required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\""
     << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/domain/detail", ss.str(), {}, headers, "application/json");
  result.result_code = resp.backend_result.result_code;
  result.result_desc = resp.backend_result.result_desc;
  if (!resp.ok) {
    if (!result.result_desc.empty()) {
      result.error = result.result_desc;
    } else {
      result.error = resp.error.empty() ? "domain detail failed" : resp.error;
    }
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto data_obj = json_helper::ParseJsonObject(data_it->second);
    auto it = data_obj.find("domainCode");
    if (it != data_obj.end()) result.domain_code = it->second;
    it = data_obj.find("domainName");
    if (it != data_obj.end()) result.domain_name = it->second;
    it = data_obj.find("domainPubKey");
    if (it != data_obj.end()) result.domain_public_key = it->second;
    it = data_obj.find("remarks");
    if (it != data_obj.end()) result.remarks = it->second;
    result.auth_user_id = GetMeaningfulJsonField(data_obj, {"authUserId", "casdoorId"});
    result.auth_user_name = GetMeaningfulJsonField(data_obj, {"authUserName", "userName",
                                                              "casdoorName", "name"});
    result.user_display_name = GetMeaningfulJsonField(data_obj, {"userDisplayName", "displayName"});
    CacheUserIdentity(result.auth_user_id, result.auth_user_name, result.user_display_name);
    it = data_obj.find("createTime");
    if (it != data_obj.end()) result.create_time = it->second;
    it = data_obj.find("domainStatus");
    if (it != data_obj.end() && !it->second.empty()) {
      try {
        result.domain_status = std::stoi(it->second);
      } catch (...) {
        result.domain_status = -1;
      }
    }
    it = data_obj.find("payType");
    if (it != data_obj.end() && !it->second.empty()) {
      try {
        result.pay_type = std::stoi(it->second);
      } catch (...) {
        result.pay_type = 0;
      }
    }
    it = data_obj.find("visibleUsers");
    if (it != data_obj.end() && !it->second.empty()) {
      auto users = json_helper::ParseJsonArray(it->second);
      for (const auto& user_obj : users) {
        VisibleUser user;
        user.auth_user_id = GetMeaningfulJsonField(user_obj, {"authUserId", "casdoorId"});
        if (user.auth_user_id.empty()) {
          continue;
        }
        CacheUserIdentity(user.auth_user_id,
                          GetMeaningfulJsonField(user_obj, {"authUserName", "userName",
                                                           "casdoorName", "name"}),
                          GetMeaningfulJsonField(user_obj, {"userDisplayName", "displayName"}));
        result.visible_users.push_back(user);
      }
    }
  }

  result.ok = true;
  return result;
}

bool Client::DetailDomain(const std::string& token, const std::string& domain_code) {
  auto result = DetailDomainInfo(token, domain_code);
  return result.ok;
}

bool Client::DisableDomain(const std::string& token, const std::string& domain_code,
                           BackendResultMeta* backend_result) {
  AssignBackendResultMeta({}, backend_result);
  if (token.empty() || domain_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\"}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/domain/disable", ss.str(), {}, headers, "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  return resp.ok;
}

bool Client::UpdateDomainRemarks(const std::string& token, const std::string& domain_code,
                                 const std::string& remarks,
                                 BackendResultMeta* backend_result, std::string* error) {
  AssignBackendResultMeta({}, backend_result);
  if (error) {
    error->clear();
  }
  if (token.empty() || domain_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\","
     << "\"remarks\":\"" << json_helper::EscapeJsonString(remarks) << "\""
     << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/domain/update/remarks", ss.str(), {}, headers,
                                 "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  if (!resp.ok && error) {
    if (!resp.error.empty()) {
      *error = resp.error;
    } else if (resp.http_code < 200 || resp.http_code >= 300) {
      *error = "http " + std::to_string(resp.http_code);
    }
  }
  return resp.ok;
}

bool Client::UpdateDomainVisibleUsers(const std::string& token, const std::string& domain_code,
                                      const std::vector<VisibleUser>& users,
                                      BackendResultMeta* backend_result, std::string* error) {
  AssignBackendResultMeta({}, backend_result);
  if (error) {
    error->clear();
  }
  if (token.empty() || domain_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{";
  ss << "\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\"";
  if (!users.empty()) {
    ss << ",\"visibleNames\":[";
    for (size_t i = 0; i < users.size(); ++i) {
      if (i > 0) ss << ",";
      const auto& u = users[i];
      std::string auth_user_id = u.auth_user_id;
      std::string auth_user_name;
      if (!ResolveAuthUserNameFromCache(auth_user_id, auth_user_name)) {
        if (error) {
          *error = "authUserName cache missing for authUserId: " + auth_user_id;
        }
        return false;
      }
      ss << "{"
         << "\"authUserId\":\"" << json_helper::EscapeJsonString(auth_user_id) << "\","
         << "\"authUserName\":\"" << json_helper::EscapeJsonString(auth_user_name) << "\""
         << "}";
    }
    ss << "]";
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/domain/update", ss.str(), {}, headers, "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  return resp.ok;
}

Client::InstanceCreateResult Client::CreateDomainInstance(
    const DomainInstance& instance, const std::vector<Client::ApplyFile>& files,
    const std::string& token, const std::string& domain_code) {
  InstanceCreateResult result;
  result.ok = false;
  if (token.empty() || domain_code.empty()) {
    result.error = "token/domainCode required";
    return result;
  }
  if (instance.volume_id.empty()) {
    result.error = "instance volume_id required";
    return result;
  }

  std::string volume_id = instance.volume_id;
  long long volume_size_bytes = instance.volume_size >= 0 ? instance.volume_size : 0;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\","
     << "\"instanceName\":\"" << json_helper::EscapeJsonString(instance.name) << "\","
     << "\"volumnId\":\"" << json_helper::EscapeJsonString(volume_id) << "\","
     << "\"volumnPath\":\"" << json_helper::EscapeJsonString(instance.disk_partition) << "\","
     << "\"volumnSize\":" << volume_size_bytes;

  if (!files.empty()) {
    ss << ",\"instanceApplyFileList\":[";
    for (size_t i = 0; i < files.size(); ++i) {
      if (i > 0) ss << ",";
      const auto& f = files[i];
      ss << "{"
         << "\"fileName\":\"" << json_helper::EscapeJsonString(f.file_name) << "\","
         << "\"filePath\":\"" << json_helper::EscapeJsonString(f.file_path) << "\","
         << "\"fileHash\":\"" << json_helper::EscapeJsonString(f.file_hash) << "\","
         << "\"fileSize\":" << f.file_size;
      if (f.is_master >= 0) {
        ss << ",\"isMaster\":" << f.is_master;
      }
      ss << "}";
    }
    ss << "]";
  }

  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/instance/create", ss.str(), {}, headers, "application/json");
  result.backend_result = resp.backend_result;
  if (!resp.ok) {
    result.error = resp.error.empty() ? "instance create failed" : resp.error;
    return result;
  }

  if (!resp.body.empty()) {
    auto parsed = json_helper::ParseJsonObject(resp.body);
    auto data_it = parsed.find("data");
    if (data_it != parsed.end() && !data_it->second.empty()) {
      auto data_obj = json_helper::ParseJsonObject(data_it->second);
      auto code_it = data_obj.find("instanceCode");
      if (code_it != data_obj.end()) {
        result.instance_code = code_it->second;
      }
      auto file_list_it = data_obj.find("fileList");
      if (file_list_it != data_obj.end() && !file_list_it->second.empty()) {
        auto list = json_helper::ParseJsonArray(file_list_it->second);
        for (const auto& item : list) {
          ApplyFile f;
          auto it_code = item.find("fileCode");
          if (it_code != item.end()) f.file_code = it_code->second;
          auto it_name = item.find("fileName");
          if (it_name != item.end()) f.file_name = it_name->second;
          auto it_path = item.find("filePath");
          if (it_path != item.end()) f.file_path = it_path->second;
          auto it_hash = item.find("fileHash");
          if (it_hash != item.end()) f.file_hash = it_hash->second;
          result.file_list.push_back(f);
        }
      }
    }
  }

  result.ok = true;
  return result;
}

Client::InstanceListResult Client::ListDomainInstances(const std::string& token,
                                                       const std::string& domain_code, int page_no,
                                                       int page_size) {
  InstanceListResult result;
  result.ok = false;
  if (token.empty() || domain_code.empty()) {
    result.error = "token/domainCode required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"pageSize\":" << page_size << ","
     << "\"pageNo\":" << page_no << ","
     << "\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\""
     << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/instance/list", ss.str(), {}, headers, "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "instance list failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto arr = json_helper::ParseJsonArray(data_it->second);
    for (const auto& item : arr) {
      InstanceListItem row;
      auto it = item.find("instanceCode");
      if (it != item.end()) row.instance_code = it->second;
      it = item.find("instanceName");
      if (it != item.end()) row.instance_name = it->second;
      it = item.find("domainCode");
      if (it != item.end()) row.domain_code = it->second;
      it = item.find("domainName");
      if (it != item.end()) row.domain_name = it->second;
      row.auth_user_id = GetMeaningfulJsonField(item, {"authUserId", "casdoorId"});
      it = item.find("userDisplayName");
      if (it != item.end()) row.user_display_name = it->second;
      it = item.find("authUserName");
      if (it != item.end()) row.auth_user_name = it->second;
      CacheUserIdentity(row.auth_user_id, row.auth_user_name, row.user_display_name);
      it = item.find("instanceStatus");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.instance_status = std::stoi(it->second);
        } catch (...) {
          row.instance_status = -1;
        }
      }
      it = item.find("volumnSize");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.volume_size = std::stoll(it->second);
        } catch (...) {
          row.volume_size = 0;
        }
      }
      it = item.find("createTime");
      if (it != item.end()) row.create_time = it->second;

      result.instances.push_back(row);
    }
  }

  result.ok = true;
  return result;
}

Client::InstanceListResult Client::ListAuditDomainInstances(const std::string& token, int page_no,
                                                            int page_size,
                                                            const std::string& domain_code) {
  InstanceListResult result;
  result.ok = false;
  if (token.empty()) {
    result.error = "token required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"pageSize\":" << page_size << ","
     << "\"pageNo\":" << page_no;
  if (!domain_code.empty()) {
    ss << ",\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\"";
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instance/listAudit", ss.str(), {}, headers,
                                 "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "instance audit list failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto arr = json_helper::ParseJsonArray(data_it->second);
    for (const auto& item : arr) {
      InstanceListItem row;
      auto it = item.find("instanceCode");
      if (it != item.end()) row.instance_code = it->second;
      it = item.find("instanceName");
      if (it != item.end()) row.instance_name = it->second;
      it = item.find("domainCode");
      if (it != item.end()) row.domain_code = it->second;
      it = item.find("domainName");
      if (it != item.end()) row.domain_name = it->second;
      row.auth_user_id = GetMeaningfulJsonField(item, {"authUserId", "casdoorId"});
      it = item.find("userDisplayName");
      if (it != item.end()) row.user_display_name = it->second;
      it = item.find("authUserName");
      if (it != item.end()) row.auth_user_name = it->second;
      CacheUserIdentity(row.auth_user_id, row.auth_user_name, row.user_display_name);
      it = item.find("instanceStatus");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.instance_status = std::stoi(it->second);
        } catch (...) {
          row.instance_status = -1;
        }
      }
      it = item.find("createTime");
      if (it != item.end()) row.create_time = it->second;

      result.instances.push_back(row);
    }
  }

  result.ok = true;
  return result;
}

Client::InstanceDetailResult Client::DetailDomainInstance(const std::string& token,
                                                          const std::string& instance_code) {
  InstanceDetailResult result;
  if (token.empty() || instance_code.empty()) {
    result.error = "token/instanceCode required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"instanceCode\":\"" << json_helper::EscapeJsonString(instance_code) << "\""
     << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/instance/detail", ss.str(), {}, headers, "application/json");
  result.result_code = resp.backend_result.result_code;
  result.result_desc = resp.backend_result.result_desc;
  auto parsed = json_helper::ParseJsonObject(resp.body);
  if (!resp.ok) {
    if (!result.result_desc.empty()) {
      result.error = result.result_desc;
    } else {
      result.error = resp.error.empty() ? "instance detail failed" : resp.error;
    }
    return result;
  }

  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto item = json_helper::ParseJsonObject(data_it->second);
    auto it = item.find("instanceCode");
    if (it != item.end()) result.instance.instance_code = it->second;
    it = item.find("instanceName");
    if (it != item.end()) result.instance.instance_name = it->second;
    it = item.find("domainCode");
    if (it != item.end()) result.instance.domain_code = it->second;
    it = item.find("domainName");
    if (it != item.end()) result.instance.domain_name = it->second;
    result.instance.auth_user_id = GetMeaningfulJsonField(item, {"authUserId", "casdoorId"});
    it = item.find("userDisplayName");
    if (it != item.end()) result.instance.user_display_name = it->second;
    it = item.find("authUserName");
    if (it != item.end()) result.instance.auth_user_name = it->second;
    CacheUserIdentity(result.instance.auth_user_id, result.instance.auth_user_name,
                      result.instance.user_display_name);
    it = item.find("instanceStatus");
    if (it != item.end() && !it->second.empty()) {
      try {
        result.instance.instance_status = std::stoi(it->second);
      } catch (...) {
        result.instance.instance_status = -1;
      }
    }
    it = item.find("volumnSize");
    if (it != item.end() && !it->second.empty()) {
      try {
        result.instance.volume_size = std::stoll(it->second);
      } catch (...) {
        result.instance.volume_size = 0;
      }
    }
    it = item.find("createTime");
    if (it != item.end()) result.instance.create_time = it->second;
    it = item.find("extra");
    if (it != item.end()) result.extra = it->second;
    it = item.find("totalRunTime");
    if (it != item.end() && !it->second.empty()) {
      try {
        result.total_run_time = std::stoi(it->second);
      } catch (...) {
        result.total_run_time = 0;
      }
    }
  }

  result.ok = true;
  return result;
}

Client::InstanceApplyAuditListResult Client::ListAuditInstanceApplies(
    const std::string& token, int apply_type, int page_no, int page_size,
    const std::string& domain_code) {
  InstanceApplyAuditListResult result;
  if (token.empty() || apply_type <= 0) {
    result.error = "token/applyType required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"pageSize\":" << page_size << ","
     << "\"pageNo\":" << page_no << ","
     << "\"applyType\":" << apply_type;
  if (!domain_code.empty()) {
    ss << ",\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\"";
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instanceApply/listAudit", ss.str(), {}, headers,
                                 "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "instanceApply listAudit failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto arr = json_helper::ParseJsonArray(data_it->second);
    for (const auto& item : arr) {
      InstanceApplyAuditListItem row;
      auto it = item.find("applyCode");
      if (it != item.end()) row.apply_code = it->second;
      it = item.find("instanceCode");
      if (it != item.end()) row.instance_code = it->second;
      it = item.find("instanceName");
      if (it != item.end()) row.instance_name = it->second;
      row.auth_user_id = GetMeaningfulJsonField(item, {"authUserId", "casdoorId"});
      it = item.find("authUserName");
      if (it != item.end()) row.auth_user_name = it->second;
      it = item.find("userDisplayName");
      if (it != item.end()) row.user_display_name = it->second;
      CacheUserIdentity(row.auth_user_id, row.auth_user_name, row.user_display_name);
      it = item.find("fileCode");
      if (it != item.end()) row.file_code = it->second;
      it = item.find("fileName");
      if (it != item.end()) row.file_name = it->second;
      it = item.find("fileSize");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.file_size = std::stoll(it->second);
        } catch (...) {
          row.file_size = 0;
        }
      }
      it = item.find("isApproved");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.is_approved = std::stoi(it->second);
        } catch (...) {
          row.is_approved = 0;
        }
      }
      it = item.find("applyTime");
      if (it != item.end()) row.apply_time = it->second;

      result.items.push_back(row);
    }
  }

  result.ok = true;
  return result;
}

Client::InstanceApplyListResult Client::ListInstanceApplies(const std::string& token,
                                                            int apply_type,
                                                            const std::string& domain_code,
                                                            int page_no, int page_size,
                                                            const std::string& instance_code) {
  InstanceApplyListResult result;
  if (token.empty() || apply_type <= 0 || domain_code.empty()) {
    result.error = "token/applyType/domainCode required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"pageSize\":" << page_size << ","
     << "\"pageNo\":" << page_no << ","
     << "\"applyType\":" << apply_type << ","
     << "\"domainCode\":\"" << json_helper::EscapeJsonString(domain_code) << "\"";
  if (!instance_code.empty()) {
    ss << ",\"instanceCode\":\"" << json_helper::EscapeJsonString(instance_code) << "\"";
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instanceApply/list", ss.str(), {}, headers,
                                 "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "instanceApply list failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto arr = json_helper::ParseJsonArray(data_it->second);
    for (const auto& item : arr) {
      InstanceApplyListItem row;
      auto it = item.find("applyCode");
      if (it != item.end()) row.apply_code = it->second;
      it = item.find("instanceCode");
      if (it != item.end()) row.instance_code = it->second;
      it = item.find("instanceName");
      if (it != item.end()) row.instance_name = it->second;
      row.auth_user_id = GetMeaningfulJsonField(item, {"authUserId", "casdoorId"});
      it = item.find("authUserName");
      if (it != item.end()) row.auth_user_name = it->second;
      it = item.find("userDisplayName");
      if (it != item.end()) row.user_display_name = it->second;
      CacheUserIdentity(row.auth_user_id, row.auth_user_name, row.user_display_name);
      it = item.find("fileCode");
      if (it != item.end()) row.file_code = it->second;
      it = item.find("fileName");
      if (it != item.end()) row.file_name = it->second;
      it = item.find("fileSize");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.file_size = std::stoll(it->second);
        } catch (...) {
          row.file_size = 0;
        }
      }
      it = item.find("isApproved");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.is_approved = std::stoi(it->second);
        } catch (...) {
          row.is_approved = 0;
        }
      }
      it = item.find("applyTime");
      if (it != item.end()) row.apply_time = it->second;

      result.items.push_back(row);
    }
  }

  result.ok = true;
  return result;
}

Client::InstanceApplyFileListResult Client::ListInstanceApplyFiles(const std::string& token,
                                                                   const std::string& apply_code,
                                                                   int page_no, int page_size) {
  InstanceApplyFileListResult result;
  if (token.empty() || apply_code.empty()) {
    result.error = "token/applyCode required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"pageSize\":" << page_size << ","
     << "\"pageNo\":" << page_no << ","
     << "\"applyCode\":\"" << json_helper::EscapeJsonString(apply_code) << "\""
     << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instanceApply/files", ss.str(), {}, headers,
                                 "application/json");
  if (!resp.ok) {
    result.error = resp.error.empty() ? "instanceApply files failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto arr = json_helper::ParseJsonArray(data_it->second);
    for (const auto& item : arr) {
      InstanceApplyFileListItem row;
      auto it = item.find("applyCode");
      if (it != item.end()) row.apply_code = it->second;
      it = item.find("fileCode");
      if (it != item.end()) row.file_code = it->second;
      it = item.find("fileName");
      if (it != item.end()) row.file_name = it->second;
      it = item.find("fileHash");
      if (it != item.end()) row.file_hash = it->second;
      it = item.find("fileSize");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.file_size = std::stoll(it->second);
        } catch (...) {
          row.file_size = 0;
        }
      }
      it = item.find("isApproved");
      if (it != item.end() && !it->second.empty()) {
        try {
          row.is_approved = std::stoi(it->second);
        } catch (...) {
          row.is_approved = 0;
        }
      }
      it = item.find("approveSign");
      if (it != item.end()) row.approve_sign = it->second;
      it = item.find("approveTime");
      if (it != item.end()) row.approve_time = it->second;
      it = item.find("rejectReason");
      if (it != item.end()) row.reject_reason = it->second;

      result.items.push_back(row);
    }
  }

  result.ok = true;
  return result;
}

Client::InstanceApplyCreateResult Client::CreateInstanceApply(
    int apply_type, const std::string& apply_reason, const std::string& instance_code,
    const std::vector<Client::ApplyFile>& files, const std::string& token) {
  InstanceApplyCreateResult result;
  result.ok = false;
  if (token.empty() || instance_code.empty()) {
    result.error = "token/instanceCode required";
    return result;
  }

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"applyType\":" << apply_type << ","
     << "\"applyReason\":\"" << json_helper::EscapeJsonString(apply_reason) << "\","
     << "\"instanceCode\":\"" << json_helper::EscapeJsonString(instance_code) << "\"";

  if (!files.empty()) {
    ss << ",\"instanceApplyFileList\":[";
    for (size_t i = 0; i < files.size(); ++i) {
      if (i > 0) ss << ",";
      const auto& f = files[i];
      ss << "{"
         << "\"fileName\":\"" << json_helper::EscapeJsonString(f.file_name) << "\","
         << "\"filePath\":\"" << json_helper::EscapeJsonString(f.file_path) << "\","
         << "\"fileHash\":\"" << json_helper::EscapeJsonString(f.file_hash) << "\","
         << "\"fileSize\":" << f.file_size;
      if (f.is_master >= 0) {
        ss << ",\"isMaster\":" << f.is_master;
      }
      ss << "}";
    }
    ss << "]";
  }

  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instanceApply/create", ss.str(), {}, headers,
                                 "application/json");
  result.backend_result = resp.backend_result;
  if (!resp.ok) {
    result.error = resp.error.empty() ? "instance apply create failed" : resp.error;
    return result;
  }

  if (!resp.body.empty()) {
    auto parsed = json_helper::ParseJsonObject(resp.body);
    auto data_it = parsed.find("data");
    if (data_it != parsed.end() && !data_it->second.empty()) {
      auto data_obj = json_helper::ParseJsonObject(data_it->second);
      auto code_it = data_obj.find("applyCode");
      if (code_it != data_obj.end()) {
        result.apply_code = code_it->second;
      }
      auto file_list_it = data_obj.find("fileList");
      if (file_list_it != data_obj.end() && !file_list_it->second.empty()) {
        auto list = json_helper::ParseJsonArray(file_list_it->second);
        for (const auto& item : list) {
          ApplyFile f;
          auto it_code = item.find("fileCode");
          if (it_code != item.end()) f.file_code = it_code->second;
          auto it_name = item.find("fileName");
          if (it_name != item.end()) f.file_name = it_name->second;
          auto it_path = item.find("filePath");
          if (it_path != item.end()) f.file_path = it_path->second;
          auto it_hash = item.find("fileHash");
          if (it_hash != item.end()) f.file_hash = it_hash->second;
          result.file_list.push_back(f);
        }
      }
    }
  }

  result.ok = true;
  return result;
}

bool Client::RemoveInstanceApplyWhitelist(const std::string& token, const std::string& apply_code,
                                          const std::string& file_code,
                                          BackendResultMeta* backend_result) {
  AssignBackendResultMeta({}, backend_result);
  if (token.empty() || apply_code.empty() || file_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"applyCode\":\"" << json_helper::EscapeJsonString(apply_code) << "\","
     << "\"fileCode\":\"" << json_helper::EscapeJsonString(file_code) << "\"}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instanceApply/removeWhitelist", ss.str(), {},
                                 headers, "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  return resp.ok;
}

bool Client::DeleteDomainInstance(const std::string& token, const std::string& instance_code,
                                  BackendResultMeta* backend_result) {
  AssignBackendResultMeta({}, backend_result);
  if (token.empty() || instance_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{\"instanceCode\":\"" << json_helper::EscapeJsonString(instance_code) << "\"}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/instance/delete", ss.str(), {}, headers, "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  return resp.ok;
}

bool Client::RunDomainInstance(const std::string& token, const std::string& instance_code,
                               BackendResultMeta* backend_result) {
  AssignBackendResultMeta({}, backend_result);
  if (token.empty() || instance_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{\"instanceCode\":\"" << json_helper::EscapeJsonString(instance_code) << "\"}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/instance/run", ss.str(), {}, headers, "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  return resp.ok;
}

bool Client::ApproveInstance(const std::string& token, const std::string& instance_code,
                             int is_approved, const std::string& encrypted_domain_pri_key,
                             BackendResultMeta* backend_result) {
  AssignBackendResultMeta({}, backend_result);
  if (token.empty() || instance_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{\"instanceCode\":\"" << json_helper::EscapeJsonString(instance_code)
     << "\",\"isApproved\":" << is_approved;
  if (is_approved == 1 && !encrypted_domain_pri_key.empty()) {
    ss << ",\"encryptedDomainPriKey\":\"" << json_helper::EscapeJsonString(encrypted_domain_pri_key)
       << "\"";
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instance/approve", ss.str(), {}, headers,
                                 "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  return resp.ok;
}

bool Client::ApproveInstanceApply(const std::string& token, const std::string& apply_code,
                                  const std::string& file_code, int is_approved,
                                  const std::string& approve_sign,
                                  const std::string& reject_reason,
                                  BackendResultMeta* backend_result) {
  AssignBackendResultMeta({}, backend_result);
  if (token.empty() || apply_code.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"applyCode\":\"" << json_helper::EscapeJsonString(apply_code) << "\","
     << "\"fileCode\":\"" << json_helper::EscapeJsonString(file_code) << "\","
     << "\"isApproved\":" << is_approved;
  if (!approve_sign.empty()) {
    ss << ",\"approveSign\":\"" << json_helper::EscapeJsonString(approve_sign) << "\"";
  }
  if (!reject_reason.empty()) {
    ss << ",\"rejectReason\":\"" << json_helper::EscapeJsonString(reject_reason) << "\"";
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp = RequestWithHeaders("POST", "/api/instanceApply/approve", ss.str(), {}, headers,
                                 "application/json");
  AssignBackendResultMeta(resp.backend_result, backend_result);
  return resp.ok;
}

bool Client::ListMessages(const std::string& token, const std::string& recipient, int page_no,
                          int page_size, int is_read, int message_type) {
  if (token.empty() || recipient.empty()) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{"
     << "\"pageSize\":" << page_size << ","
     << "\"pageNo\":" << page_no;
  if (is_read >= 0) {
    ss << ",\"isRead\":" << is_read;
  }
  if (message_type >= 0) {
    ss << ",\"messageType\":" << message_type;
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/message/list", ss.str(), {}, headers, "application/json");
  if (!resp.ok) {
    return false;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    return false;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto data_it = parsed.find("data");
  if (data_it == parsed.end() || data_it->second.empty()) {
    return true;
  }

  auto items = json_helper::ParseJsonArray(data_it->second);
  for (const auto& item : items) {
    auto code_it = item.find("messageCode");
    if (code_it == item.end() || code_it->second.empty()) {
      continue;
    }

    Message msg;
    msg.recipient = recipient;
    msg.message_code = code_it->second;

    auto field_it = item.find("message");
    if (field_it != item.end()) {
      msg.content = field_it->second;
    }

    field_it = item.find("isRead");
    if (field_it != item.end()) {
      msg.read = (field_it->second == "1" || field_it->second == "true");
    }

    field_it = item.find("createTime");
    if (field_it != item.end()) {
      msg.created_at = field_it->second;
    }

    field_it = item.find("extInfo");
    if (field_it != item.end()) {
      msg.extra_info = field_it->second;
    }

    if (!db.AddMessage(msg)) {
      return false;
    }
  }

  return true;
}

bool Client::UpdateMessage(const std::string& token, const std::string& message_code, int is_read,
                           int is_deleted) {
  if (token.empty() || message_code.empty()) return false;
  if (is_read < 0 && is_deleted < 0) return false;

  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "{";
  bool first = true;
  auto add_field = [&](const std::string& key, const std::string& value) {
    if (!first) ss << ",";
    ss << "\"" << key << "\":\"" << json_helper::EscapeJsonString(value) << "\"";
    first = false;
  };
  auto add_number = [&](const std::string& key, long long value) {
    if (!first) ss << ",";
    ss << "\"" << key << "\":" << value;
    first = false;
  };

  add_field("messageCode", message_code);
  if (is_read >= 0) {
    add_number("isRead", is_read);
  }
  if (is_deleted >= 0) {
    add_number("isDeleted", is_deleted);
  }
  ss << "}";

  std::vector<std::pair<std::string, std::string>> headers;
  headers.push_back({"token", token});
  auto resp =
      RequestWithHeaders("POST", "/api/message/update", ss.str(), {}, headers, "application/json");
  return resp.ok;
}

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
  CacheUserIdentity(result.info.auth_user_id, result.info.auth_user_name, result.info.display_name,
                    result.info.phone, result.info.email, result.info.avatar,
                    result.info.last_signin_time);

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
