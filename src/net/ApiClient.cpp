#include "ApiClient.h"

#include "utils/JsonHelper.h"
#include <curl/curl.h>
#include <openssl/evp.h>
#include <algorithm>
#include <iostream>
#include <limits>
#include <cctype>
#include <sstream>
#include <iomanip>

namespace ApiClient {

namespace {
size_t writeCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    if (!userdata || !ptr) {
        return 0;
    }
    std::string* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

std::string trimSlashes(const std::string& input) {
    std::string out = input;
    while (!out.empty() && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

bool shouldLogBackendResponse(const std::string& endpoint) {
    std::string path = endpoint;
    if (path.empty()) {
        return true;
    }
    if (path.front() != '/') {
        path = "/" + path;
    }
    if (path == "/sync" || path.rfind("/sync/", 0) == 0 ||
        path == "/api/sync" || path.rfind("/api/sync/", 0) == 0) {
        return false;
    }
    return true;
}

struct SimpleHttpResponse {
    bool ok = false;
    long httpCode = 0;
    std::string body;
    std::string error;
};

SimpleHttpResponse simpleRequest(const std::string& method,
                                 const std::string& url,
                                 const std::string& body,
                                 const std::vector<std::pair<std::string, std::string>>& extraHeaders,
                                 const std::string& contentType) {
    SimpleHttpResponse resp;

    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.error = "curl init failed";
        return resp;
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);

    struct curl_slist* curlHeaders = nullptr;
    curlHeaders = curl_slist_append(curlHeaders, "Accept: application/json");
    if (!contentType.empty()) {
        curlHeaders = curl_slist_append(curlHeaders, ("Content-Type: " + contentType).c_str());
    }
    for (const auto& header : extraHeaders) {
        if (header.first.empty()) continue;
        curlHeaders = curl_slist_append(curlHeaders, (header.first + ": " + header.second).c_str());
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, curlHeaders);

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

    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.httpCode);

    curl_slist_free_all(curlHeaders);
    curl_easy_cleanup(curl);

    resp.ok = resp.error.empty() && resp.httpCode >= 200 && resp.httpCode < 300;
    return resp;
}

void logOpenBaoUrl(const std::string& url) {
    std::cerr << "[openbao] url=" << url << std::endl;
}

bool looksLikeJwt(const std::string& token) {
    return std::count(token.begin(), token.end(), '.') == 2;
}

std::string base64EncodeString(const std::string& input) {
    if (input.empty()) return "";
    if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return "";
    }

    const auto outLen = 4 * ((input.size() + 2) / 3);
    std::string out;
    out.resize(outLen);

    int produced = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(&out[0]),
                                   reinterpret_cast<const unsigned char*>(input.data()),
                                   static_cast<int>(input.size()));
    if (produced <= 0) {
        return "";
    }
    out.resize(static_cast<size_t>(produced));
    return out;
}

std::string base64DecodeString(const std::string& input) {
    if (input.empty()) return "";
    if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return "";
    }

    std::string out;
    out.resize(input.size());
    int decoded = EVP_DecodeBlock(
        reinterpret_cast<unsigned char*>(&out[0]),
        reinterpret_cast<const unsigned char*>(input.data()),
        static_cast<int>(input.size()));
    if (decoded < 0) {
        return "";
    }

    size_t padding = 0;
    if (!input.empty() && input.back() == '=') padding++;
    if (input.size() > 1 && input[input.size() - 2] == '=') padding++;
    size_t finalLen = static_cast<size_t>(decoded);
    if (padding <= finalLen) {
        finalLen -= padding;
    }
    out.resize(finalLen);
    return out;
}

std::string openBaoErrorFromBody(const std::string& body) {
    if (body.empty()) return "";
    auto parsed = JsonHelper::parseJsonObject(body);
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
    std::string clientToken;
    std::string entityId;
};

bool openBaoLogin(const std::string& openBaoBaseUrl,
                  const std::string& jwt,
                  OpenBaoLoginInfo& out,
                  std::string& error) {
    if (openBaoBaseUrl.empty()) {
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
       << "\"jwt\":\"" << JsonHelper::escapeJsonString(jwt) << "\""
       << "}";

    const std::string url = openBaoBaseUrl + "/v1/auth/jwt/login";
    logOpenBaoUrl(url);
    auto resp = simpleRequest("POST", url, ss.str(), {}, "application/json");
    if (!resp.ok) {
        auto err = openBaoErrorFromBody(resp.body);
        if (!err.empty()) {
            error = "openbao jwt login failed: " + err;
        } else if (!resp.error.empty()) {
            error = "openbao jwt login failed: " + resp.error;
        } else {
            error = "openbao jwt login failed (http " + std::to_string(resp.httpCode) + ")";
        }
        return false;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto authIt = parsed.find("auth");
    if (authIt == parsed.end() || authIt->second.empty()) {
        error = "openbao jwt login missing auth";
        return false;
    }
    auto authObj = JsonHelper::parseJsonObject(authIt->second);
    auto tokenIt = authObj.find("client_token");
    auto entityIt = authObj.find("entity_id");
    if (tokenIt == authObj.end() || tokenIt->second.empty()) {
        error = "openbao jwt login missing client_token";
        return false;
    }
    if (entityIt == authObj.end() || entityIt->second.empty()) {
        error = "openbao jwt login missing entity_id";
        return false;
    }
    out.clientToken = tokenIt->second;
    out.entityId = entityIt->second;
    return true;
}

bool openBaoEnsureTransitKey(const std::string& openBaoBaseUrl,
                            const std::string& baoToken,
                            const std::string& entityId,
                            std::string& error) {
    if (openBaoBaseUrl.empty() || baoToken.empty() || entityId.empty()) {
        error = "openbao baseUrl/token/entityId required";
        return false;
    }

    const std::string keyName = "user-" + entityId;
    const std::string keyUrl = openBaoBaseUrl + "/v1/transit/keys/" + keyName;
    std::vector<std::pair<std::string, std::string>> headers = {{"X-Vault-Token", baoToken}};

    logOpenBaoUrl(keyUrl);
    auto readResp = simpleRequest("GET", keyUrl, "", headers, "application/json");
    if (readResp.ok) {
        return true;
    }
    if (readResp.httpCode != 404) {
        auto err = openBaoErrorFromBody(readResp.body);
        if (!err.empty()) {
            error = "openbao transit key read failed: " + err;
        } else if (!readResp.error.empty()) {
            error = "openbao transit key read failed: " + readResp.error;
        } else {
            error = "openbao transit key read failed (http " + std::to_string(readResp.httpCode) + ")";
        }
        return false;
    }

    logOpenBaoUrl(keyUrl);
    auto createResp = simpleRequest("POST", keyUrl, "{}", headers, "application/json");
    if (createResp.ok) {
        return true;
    }

    auto err = openBaoErrorFromBody(createResp.body);
    if (!err.empty()) {
        error = "openbao transit key create failed: " + err;
    } else if (!createResp.error.empty()) {
        error = "openbao transit key create failed: " + createResp.error;
    } else {
        error = "openbao transit key create failed (http " + std::to_string(createResp.httpCode) + ")";
    }
    return false;
}

bool openBaoTransitEncrypt(const std::string& openBaoBaseUrl,
                           const std::string& baoToken,
                           const std::string& entityId,
                           const std::string& plaintext,
                           std::string& ciphertextOut,
                           std::string& error) {
    if (openBaoBaseUrl.empty() || baoToken.empty() || entityId.empty()) {
        error = "openbao baseUrl/token/entityId required";
        return false;
    }
    if (plaintext.empty()) {
        error = "plaintext empty";
        return false;
    }

    std::string b64 = base64EncodeString(plaintext);
    if (b64.empty()) {
        error = "base64 encode failed";
        return false;
    }

    const std::string keyName = "user-" + entityId;
    const std::string encryptUrl = openBaoBaseUrl + "/v1/transit/encrypt/" + keyName;
    std::vector<std::pair<std::string, std::string>> headers = {{"X-Vault-Token", baoToken}};

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"plaintext\":\"" << b64 << "\""
       << "}";

    logOpenBaoUrl(encryptUrl);
    auto resp = simpleRequest("POST", encryptUrl, ss.str(), headers, "application/json");
    if (!resp.ok) {
        auto err = openBaoErrorFromBody(resp.body);
        if (!err.empty()) {
            error = "openbao transit encrypt failed: " + err;
        } else if (!resp.error.empty()) {
            error = "openbao transit encrypt failed: " + resp.error;
        } else {
            error = "openbao transit encrypt failed (http " + std::to_string(resp.httpCode) + ")";
        }
        return false;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt == parsed.end() || dataIt->second.empty()) {
        error = "openbao transit encrypt missing data";
        return false;
    }
    auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
    auto ctIt = dataObj.find("ciphertext");
    if (ctIt == dataObj.end() || ctIt->second.empty()) {
        error = "openbao transit encrypt missing ciphertext";
        return false;
    }

    ciphertextOut = ctIt->second;
    return true;
}

bool openBaoTransitDecrypt(const std::string& openBaoBaseUrl,
                           const std::string& baoToken,
                           const std::string& entityId,
                           const std::string& ciphertext,
                           std::string& plaintextOut,
                           std::string& error) {
    if (openBaoBaseUrl.empty() || baoToken.empty() || entityId.empty()) {
        error = "openbao baseUrl/token/entityId required";
        return false;
    }
    if (ciphertext.empty()) {
        error = "ciphertext empty";
        return false;
    }

    const std::string keyName = "user-" + entityId;
    const std::string decryptUrl = openBaoBaseUrl + "/v1/transit/decrypt/" + keyName;
    std::vector<std::pair<std::string, std::string>> headers = {{"X-Vault-Token", baoToken}};

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"ciphertext\":\"" << JsonHelper::escapeJsonString(ciphertext) << "\""
       << "}";

    std::cout << "[openbao] /v1/transit/decrypt 入参: " << ss.str() << std::endl;
    logOpenBaoUrl(decryptUrl);
    auto resp = simpleRequest("POST", decryptUrl, ss.str(), headers, "application/json");
    std::cout << "[openbao] /v1/transit/decrypt 返回: "
              << (resp.body.empty() ? "{}" : resp.body) << std::endl;
    if (!resp.ok) {
        auto err = openBaoErrorFromBody(resp.body);
        if (!err.empty()) {
            error = "openbao transit decrypt failed: " + err;
        } else if (!resp.error.empty()) {
            error = "openbao transit decrypt failed: " + resp.error;
        } else {
            error = "openbao transit decrypt failed (http " + std::to_string(resp.httpCode) + ")";
        }
        return false;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt == parsed.end() || dataIt->second.empty()) {
        error = "openbao transit decrypt missing data";
        return false;
    }
    auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
    auto ptIt = dataObj.find("plaintext");
    if (ptIt == dataObj.end() || ptIt->second.empty()) {
        error = "openbao transit decrypt missing plaintext";
        return false;
    }

    plaintextOut = base64DecodeString(ptIt->second);
    if (plaintextOut.empty()) {
        error = "openbao transit decrypt base64 decode failed";
        return false;
    }
    return true;
}

} // namespace

Client& Client::instance() {
    static Client client;
    return client;
}

Client::Client()
    : m_baseUrl(DOMAIN_MGR_SERVICE_URL)
    , m_enabled(ENABLE_BACKEND_API != 0)
{
    curl_global_init(CURL_GLOBAL_DEFAULT);
    m_baseUrl = trimSlashes(m_baseUrl);
}

bool Client::enabled() const {
    return m_enabled && !m_baseUrl.empty();
}

const std::string& Client::baseUrl() const {
    return m_baseUrl;
}

Client::ApiResponse Client::request(const std::string& method,
                                    const std::string& endpoint,
                                    const std::string& body,
                                    const std::vector<std::pair<std::string, std::string>>& query) {
    return requestWithHeaders(method, endpoint, body, query, {}, "application/json");
}

Client::ApiResponse Client::requestWithHeaders(const std::string& method,
                                               const std::string& endpoint,
                                               const std::string& body,
                                               const std::vector<std::pair<std::string, std::string>>& query,
                                               const std::vector<std::pair<std::string, std::string>>& extraHeaders,
                                               const std::string& contentType) {
    ApiResponse resp;
    if (!enabled()) {
        resp.error = "backend disabled";
        return resp;
    }

    CURL* curl = curl_easy_init();
    if (!curl) {
        resp.error = "curl init failed";
        return resp;
    }

    std::string url = buildUrl(endpoint, query, curl);
    if (shouldLogBackendResponse(endpoint)) {
        std::cout << endpoint << " 请求: "
                  << (body.empty() ? "{}" : body) << std::endl;
    }
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);

    struct curl_slist* curlHeaders = nullptr;
    curlHeaders = curl_slist_append(curlHeaders, "Accept: application/json");
    if (!contentType.empty()) {
        curlHeaders = curl_slist_append(curlHeaders, ("Content-Type: " + contentType).c_str());
    }
    for (const auto& header : extraHeaders) {
        if (header.first.empty()) continue;
        curlHeaders = curl_slist_append(curlHeaders, (header.first + ": " + header.second).c_str());
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, curlHeaders);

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

    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.httpCode);

    curl_slist_free_all(curlHeaders);
    curl_easy_cleanup(curl);

    if (shouldLogBackendResponse(endpoint)) {
        std::cout << endpoint << " 返回: "
                  << (resp.body.empty() ? "{}" : resp.body) << std::endl;
    }

    resp.ok = isResponseSuccess(resp);
    return resp;
}

bool Client::isResponseSuccess(const ApiResponse& response) const {
    if (response.httpCode < 200 || response.httpCode >= 300) {
        return false;
    }
    if (response.body.empty()) {
        return true;
    }
    auto parsed = JsonHelper::parseJsonObject(response.body);
    auto it = parsed.find("resultCode");
    if (it == parsed.end()) {
        return false;
    }
    return it->second == "200";
}

std::string Client::buildUrl(const std::string& endpoint,
                             const std::vector<std::pair<std::string, std::string>>& query,
                             void* curlHandle) const {
    std::string path = endpoint;
    if (!path.empty() && path.front() != '/') {
        path = "/" + path;
    }
    std::string url = m_baseUrl + path;
    if (!query.empty() && curlHandle) {
        url += "?";
        for (size_t i = 0; i < query.size(); ++i) {
            if (i > 0) url += "&";
            char* keyEscaped = curl_easy_escape(static_cast<CURL*>(curlHandle), query[i].first.c_str(), 0);
            char* valEscaped = curl_easy_escape(static_cast<CURL*>(curlHandle), query[i].second.c_str(), 0);
            if (keyEscaped) {
                url += keyEscaped;
                curl_free(keyEscaped);
            }
            url += "=";
            if (valEscaped) {
                url += valEscaped;
                curl_free(valEscaped);
            }
        }
    }
    return url;
}

std::string Client::buildDomainInstanceJson(const DomainInstance& instance) const {
    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{";
    bool first = true;
    auto addField = [&](const std::string& key, const std::string& value) {
        if (!first) ss << ",";
        ss << "\"" << key << "\":\"" << JsonHelper::escapeJsonString(value) << "\"";
        first = false;
    };
    auto addNumber = [&](const std::string& key, long long value) {
        if (value == 0) return;
        if (!first) ss << ",";
        ss << "\"" << key << "\":" << value;
        first = false;
    };

    if (instance.id > 0) {
        addField("id", std::to_string(instance.id));
    }
    addField("instanceCode", instance.instanceCode);
    addField("pubKey", instance.domainPubKey);
    addField("status", instance.status);
    addField("name", instance.name);
    addField("creator", instance.creator);
    addField("diskPartition", instance.diskPartition);
    addField("createdAt", instance.createdAt);
    addField("duration", instance.duration);
    addField("volumnId", instance.volumnId);
    addNumber("volumnSize", instance.volumnSize);
    addField("authFile", instance.authFile);
    addField("acl", instance.acl);

    addField("extra", instance.extra);

    ss << "}";
    return ss.str();
}



Client::DomainCreateResult Client::createDomain(const Domain& domain,
                                                const std::vector<VisibleUser>& users,
                                                const std::string& token) {
    DomainCreateResult result;
    result.ok = false;

    if (token.empty()) {
        result.error = "token required";
        return result;
    }

    if (domain.privateKey.empty()) {
        result.error = "domain privateKey required";
        return result;
    }

    const std::string openBaoBaseUrl = trimSlashes(OPENBAO_SERVICE_URL);
    if (openBaoBaseUrl.empty()) {
        result.error = "OPENBAO_SERVICE_URL empty";
        return result;
    }

    std::string openBaoJwt;
    const char* envJwt = std::getenv("DV_OPENBAO_JWT");
    if (!envJwt || !*envJwt) {
        envJwt = std::getenv("CASDOOR_ID_TOKEN");
    }
    if (envJwt && *envJwt) {
        openBaoJwt = envJwt;
    } else {
        openBaoJwt = token;
    }

    if (!looksLikeJwt(openBaoJwt)) {
        result.error =
            "openbao jwt missing/invalid (expected Casdoor id_token JWT). Set env DV_OPENBAO_JWT (or CASDOOR_ID_TOKEN).";
        return result;
    }

    OpenBaoLoginInfo loginInfo;
    std::string openBaoErr;
    if (!openBaoLogin(openBaoBaseUrl, openBaoJwt, loginInfo, openBaoErr)) {
        result.error = openBaoErr.empty() ? "openbao login failed" : openBaoErr;
        return result;
    }
    if (!openBaoEnsureTransitKey(openBaoBaseUrl, loginInfo.clientToken, loginInfo.entityId, openBaoErr)) {
        result.error = openBaoErr.empty() ? "openbao transit key ensure failed" : openBaoErr;
        return result;
    }

    std::string encryptedPriKey;
    if (!openBaoTransitEncrypt(openBaoBaseUrl, loginInfo.clientToken, loginInfo.entityId,
                               domain.privateKey, encryptedPriKey, openBaoErr)) {
        result.error = openBaoErr.empty() ? "openbao transit encrypt failed" : openBaoErr;
        return result;
    }

    int payType = 0;
    if (domain.payer == "创建者") {
        payType = 1;
    } else if (domain.payer == "使用者") {
        payType = 2;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{";
    bool first = true;
    auto addField = [&](const std::string& key, const std::string& value) {
        if (value.empty()) return;
        if (!first) ss << ",";
        ss << "\"" << key << "\":\"" << JsonHelper::escapeJsonString(value) << "\"";
        first = false;
    };
    auto addNumber = [&](const std::string& key, long long value) {
        if (!first) ss << ",";
        ss << "\"" << key << "\":" << value;
        first = false;
    };

    addField("domainName", domain.name);
    addField("domainPubKey", domain.publicKey);
    addField("domainPriKey", encryptedPriKey);
    addField("remarks", domain.description);
    addNumber("payType", payType);

    if (!users.empty()) {
        if (!first) ss << ",";
        ss << "\"visibleNames\":[";
        for (size_t i = 0; i < users.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "{"
               << "\"authUserId\":\"" << JsonHelper::escapeJsonString(users[i].authUserId) << "\","
               << "\"authUserName\":\"" << JsonHelper::escapeJsonString(users[i].authUserName) << "\""
               << "}";
        }
        ss << "]";
        first = false;
    }

    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/domain/create", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "domain create failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto codeIt = dataObj.find("domainCode");
        if (codeIt != dataObj.end()) {
            result.domainCode = codeIt->second;
        }
    }

    result.ok = true;
    return result;
}

Client::DomainListResult Client::listDomains(const std::string& token, int pageNo, int pageSize, int creatorType) {
    DomainListResult result;
    result.ok = false;
    if (token.empty()) {
        result.error = "token required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"pageSize\":" << pageSize << ","
       << "\"pageNo\":" << pageNo;
    if (creatorType > 0) {
        ss << ",\"creatorType\":" << creatorType;
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/domain/list", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "domain list failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto arr = JsonHelper::parseJsonArray(dataIt->second);
        for (const auto& item : arr) {
            DomainListItem row;
            auto codeIt = item.find("domainCode");
            if (codeIt != item.end()) row.domainCode = codeIt->second;
            auto nameIt = item.find("domainName");
            if (nameIt != item.end()) row.domainName = nameIt->second;
            auto pubKeyIt = item.find("domainPubKey");
            if (pubKeyIt != item.end()) row.domainPubKey = pubKeyIt->second;
            auto statusIt = item.find("domainStatus");
            if (statusIt != item.end() && !statusIt->second.empty()) {
                try {
                    row.domainStatus = std::stoi(statusIt->second);
                } catch (...) {
                    row.domainStatus = -1;
                }
            }
            auto auditIt = item.find("auditCount");
            if (auditIt != item.end() && !auditIt->second.empty()) {
                try {
                    row.auditCount = std::stoi(auditIt->second);
                } catch (...) {
                    row.auditCount = 0;
                }
            }
            result.domains.push_back(row);
        }
    }

    result.ok = true;
    return result;
}

Client::DomainDetailResult Client::detailDomainInfo(const std::string& token, const std::string& domainCode, long long version) {
    DomainDetailResult result;
    if (token.empty() || domainCode.empty()) {
        result.error = "token/domainCode required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"domainCode\":\"" << JsonHelper::escapeJsonString(domainCode) << "\"";
    if (version > 0) {
        ss << ",\"version\":" << version;
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/domain/detail", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "domain detail failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto it = dataObj.find("domainCode");
        if (it != dataObj.end()) result.domainCode = it->second;
        it = dataObj.find("domainName");
        if (it != dataObj.end()) result.domainName = it->second;
        it = dataObj.find("domainPubKey");
        if (it != dataObj.end()) result.domainPubKey = it->second;
        it = dataObj.find("remarks");
        if (it != dataObj.end()) result.remarks = it->second;
        it = dataObj.find("userDisplayName");
        if (it != dataObj.end() && !it->second.empty()) {
            result.userName = it->second;
        } else {
            it = dataObj.find("userName");
            if (it != dataObj.end()) result.userName = it->second;
        }
        it = dataObj.find("createTime");
        if (it != dataObj.end()) result.createTime = it->second;
        it = dataObj.find("domainStatus");
        if (it != dataObj.end() && !it->second.empty()) {
            try {
                result.domainStatus = std::stoi(it->second);
            } catch (...) {
                result.domainStatus = -1;
            }
        }
        it = dataObj.find("payType");
        if (it != dataObj.end() && !it->second.empty()) {
            try {
                result.payType = std::stoi(it->second);
            } catch (...) {
                result.payType = 0;
            }
        }
        it = dataObj.find("visibleUsers");
        if (it != dataObj.end() && !it->second.empty()) {
            auto users = JsonHelper::parseJsonArray(it->second);
            for (const auto& userObj : users) {
                VisibleUser user;
                auto fieldIt = userObj.find("authUserId");
                if (fieldIt != userObj.end() && !fieldIt->second.empty()) user.authUserId = fieldIt->second;
                fieldIt = userObj.find("authUserName");
                if (fieldIt != userObj.end() && !fieldIt->second.empty()) user.authUserName = fieldIt->second;
                std::string userDisplayName;
                fieldIt = userObj.find("userDisplayName");
                if (fieldIt != userObj.end()) userDisplayName = fieldIt->second;

                std::string account;
                // Account should map to auth user name in latest protocol.
                if (!user.authUserName.empty()) account = user.authUserName;
                if (account.empty() && !userDisplayName.empty()) {
                    account = userDisplayName;
                }
                fieldIt = userObj.find("userName");
                if (fieldIt != userObj.end() && !fieldIt->second.empty()) account = fieldIt->second;
                if (account.empty()) {
                    fieldIt = userObj.find("account");
                    if (fieldIt != userObj.end() && !fieldIt->second.empty()) account = fieldIt->second;
                }
                user.account = account;
                result.visibleUsers.push_back(user);
            }
        }
    }

    result.ok = true;
    return result;
}

bool Client::detailDomain(const std::string& token, const std::string& domainCode, long long version) {
    auto result = detailDomainInfo(token, domainCode, version);
    return result.ok;
}

bool Client::disableDomain(const std::string& token, const std::string& domainCode) {
    if (token.empty() || domainCode.empty()) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"domainCode\":\"" << JsonHelper::escapeJsonString(domainCode) << "\"}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/domain/disable", ss.str(), {}, headers, "application/json");
    return resp.ok;
}

bool Client::updateDomainVisibleUsers(const std::string& token, const std::string& domainCode,
                                      const std::vector<VisibleUser>& users) {
    if (token.empty() || domainCode.empty()) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{";
    ss << "\"domainCode\":\"" << JsonHelper::escapeJsonString(domainCode) << "\"";
    if (!users.empty()) {
        ss << ",\"visibleNames\":[";
        for (size_t i = 0; i < users.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& u = users[i];
            std::string authUserId = u.authUserId;
            std::string authUserName = u.authUserName.empty() ? u.account : u.authUserName;
            ss << "{"
               << "\"authUserId\":\"" << JsonHelper::escapeJsonString(authUserId) << "\","
               << "\"authUserName\":\"" << JsonHelper::escapeJsonString(authUserName) << "\""
               << "}";
        }
        ss << "]";
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/domain/update", ss.str(), {}, headers, "application/json");
    return resp.ok;
}

Client::InstanceCreateResult Client::createDomainInstance(const DomainInstance& instance, const std::vector<Client::ApplyFile>& files,
                                                          const std::string& token, const std::string& domainCode) {
    InstanceCreateResult result;
    result.ok = false;
    if (token.empty() || domainCode.empty()) {
        result.error = "token/domainCode required";
        return result;
    }

    int totalRunTime = 0;
    if (!instance.duration.empty()) {
        try {
            totalRunTime = std::stoi(instance.duration);
        } catch (...) {
            totalRunTime = 0;
        }
    }

    std::string volumnId = instance.volumnId.empty() ? std::to_string(instance.id) : instance.volumnId;
    long long volumnSizeBytes = instance.volumnSize >= 0 ? instance.volumnSize : 0;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"domainCode\":\"" << JsonHelper::escapeJsonString(domainCode) << "\","
       << "\"instanceName\":\"" << JsonHelper::escapeJsonString(instance.name) << "\","
       << "\"totalRunTime\":" << totalRunTime << ","
       << "\"volumnId\":\"" << JsonHelper::escapeJsonString(volumnId) << "\","
       << "\"volumnPath\":\"" << JsonHelper::escapeJsonString(instance.diskPartition) << "\","
       << "\"volumnSize\":" << volumnSizeBytes;

    if (!files.empty()) {
        ss << ",\"instanceApplyFileList\":[";
        for (size_t i = 0; i < files.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& f = files[i];
            double sizeMb = f.fileSize >= 0 ? (static_cast<double>(f.fileSize) / (1024.0 * 1024.0)) : 0.0;
            std::ostringstream sizeSs;
            sizeSs.imbue(std::locale::classic());
            sizeSs.setf(std::ios::fixed);
            sizeSs << std::setprecision(2) << sizeMb;
            ss << "{"
               << "\"fileName\":\"" << JsonHelper::escapeJsonString(f.fileName) << "\","
               << "\"filePath\":\"" << JsonHelper::escapeJsonString(f.filePath) << "\","
               << "\"fileHash\":\"" << JsonHelper::escapeJsonString(f.fileHash) << "\","
               << "\"fileSizeMb\":" << sizeSs.str() << ","
               << "\"fileSize\":" << f.fileSize
               << "}";
        }
        ss << "]";
    }

    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instance/create", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "instance create failed" : resp.error;
        return result;
    }

    if (!resp.body.empty()) {
        auto parsed = JsonHelper::parseJsonObject(resp.body);
        auto dataIt = parsed.find("data");
        if (dataIt != parsed.end() && !dataIt->second.empty()) {
            auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
            auto codeIt = dataObj.find("instanceCode");
            if (codeIt != dataObj.end()) {
                result.instanceCode = codeIt->second;
            }
            auto fileListIt = dataObj.find("fileList");
            if (fileListIt != dataObj.end() && !fileListIt->second.empty()) {
                auto list = JsonHelper::parseJsonArray(fileListIt->second);
                for (const auto& item : list) {
                    ApplyFile f;
                    auto itCode = item.find("fileCode");
                    if (itCode != item.end()) f.fileCode = itCode->second;
                    auto itName = item.find("fileName");
                    if (itName != item.end()) f.fileName = itName->second;
                    auto itPath = item.find("filePath");
                    if (itPath != item.end()) f.filePath = itPath->second;
                    auto itHash = item.find("fileHash");
                    if (itHash != item.end()) f.fileHash = itHash->second;
                    result.fileList.push_back(f);
                }
            }
        }
    }

    result.ok = true;
    return result;
}

Client::InstanceListResult Client::listDomainInstances(const std::string& token, const std::string& domainCode,
                                                       int pageNo, int pageSize) {
    InstanceListResult result;
    result.ok = false;
    if (token.empty() || domainCode.empty()) {
        result.error = "token/domainCode required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"pageSize\":" << pageSize << ","
       << "\"pageNo\":" << pageNo << ","
       << "\"domainCode\":\"" << JsonHelper::escapeJsonString(domainCode) << "\""
       << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instance/list", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "instance list failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto arr = JsonHelper::parseJsonArray(dataIt->second);
        for (const auto& item : arr) {
            InstanceListItem row;
            auto it = item.find("instanceCode");
            if (it != item.end()) row.instanceCode = it->second;
            it = item.find("instanceName");
            if (it != item.end()) row.instanceName = it->second;
            it = item.find("domainCode");
            if (it != item.end()) row.domainCode = it->second;
            it = item.find("domainName");
            if (it != item.end()) row.domainName = it->second;
            it = item.find("userDisplayName");
            if (it != item.end()) row.userDisplayName = it->second;
            it = item.find("authUserName");
            if (it != item.end()) row.authUserName = it->second;
            it = item.find("instanceStatus");
            if (it != item.end() && !it->second.empty()) {
                try {
                    row.instanceStatus = std::stoi(it->second);
                } catch (...) {
                    row.instanceStatus = -1;
                }
            }
            it = item.find("volumnSize");
            if (it != item.end() && !it->second.empty()) {
                try {
                    row.volumnSize = std::stoll(it->second);
                } catch (...) {
                    row.volumnSize = 0;
                }
            }
            it = item.find("createTime");
            if (it != item.end()) row.createTime = it->second;

            result.instances.push_back(row);
        }
    }

    result.ok = true;
    return result;
}

Client::InstanceListResult Client::listAuditDomainInstances(const std::string& token,
                                                            int pageNo,
                                                            int pageSize,
                                                            const std::string& domainCode) {
    InstanceListResult result;
    result.ok = false;
    if (token.empty()) {
        result.error = "token required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"pageSize\":" << pageSize << ","
       << "\"pageNo\":" << pageNo;
    if (!domainCode.empty()) {
        ss << ",\"domainCode\":\"" << JsonHelper::escapeJsonString(domainCode) << "\"";
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instance/listAudit", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "instance audit list failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto arr = JsonHelper::parseJsonArray(dataIt->second);
        for (const auto& item : arr) {
            InstanceListItem row;
            auto it = item.find("instanceCode");
            if (it != item.end()) row.instanceCode = it->second;
            it = item.find("instanceName");
            if (it != item.end()) row.instanceName = it->second;
            it = item.find("domainCode");
            if (it != item.end()) row.domainCode = it->second;
            it = item.find("domainName");
            if (it != item.end()) row.domainName = it->second;
            it = item.find("userDisplayName");
            if (it != item.end()) row.userDisplayName = it->second;
            it = item.find("authUserName");
            if (it != item.end()) row.authUserName = it->second;
            it = item.find("instanceStatus");
            if (it != item.end() && !it->second.empty()) {
                try {
                    row.instanceStatus = std::stoi(it->second);
                } catch (...) {
                    row.instanceStatus = -1;
                }
            }
            it = item.find("createTime");
            if (it != item.end()) row.createTime = it->second;

            result.instances.push_back(row);
        }
    }

    result.ok = true;
    return result;
}

Client::InstanceDetailResult Client::detailDomainInstance(const std::string& token, const std::string& instanceCode) {
    InstanceDetailResult result;
    if (token.empty() || instanceCode.empty()) {
        result.error = "token/instanceCode required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"instanceCode\":\"" << JsonHelper::escapeJsonString(instanceCode) << "\""
       << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instance/detail", ss.str(), {}, headers, "application/json");
    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto codeIt = parsed.find("resultCode");
    if (codeIt != parsed.end() && !codeIt->second.empty()) {
        try {
            result.resultCode = std::stoi(codeIt->second);
        } catch (...) {
            result.resultCode = 0;
        }
    }
    auto descIt = parsed.find("resultDesc");
    if (descIt != parsed.end()) {
        result.resultDesc = descIt->second;
    }
    if (!resp.ok) {
        if (!result.resultDesc.empty()) {
            result.error = result.resultDesc;
        } else {
            result.error = resp.error.empty() ? "instance detail failed" : resp.error;
        }
        return result;
    }

    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto item = JsonHelper::parseJsonObject(dataIt->second);
        auto it = item.find("instanceCode");
        if (it != item.end()) result.instance.instanceCode = it->second;
        it = item.find("instanceName");
        if (it != item.end()) result.instance.instanceName = it->second;
        it = item.find("userDisplayName");
        if (it != item.end()) result.instance.userDisplayName = it->second;
        it = item.find("authUserName");
        if (it != item.end()) result.instance.authUserName = it->second;
        it = item.find("instanceStatus");
        if (it != item.end() && !it->second.empty()) {
            try {
                result.instance.instanceStatus = std::stoi(it->second);
            } catch (...) {
                result.instance.instanceStatus = -1;
            }
        }
        it = item.find("volumnSize");
        if (it != item.end() && !it->second.empty()) {
            try {
                result.instance.volumnSize = std::stoll(it->second);
            } catch (...) {
                result.instance.volumnSize = 0;
            }
        }
        it = item.find("createTime");
        if (it != item.end()) result.instance.createTime = it->second;
        it = item.find("extra");
        if (it != item.end()) result.extra = it->second;
        it = item.find("totalRunTime");
        if (it != item.end() && !it->second.empty()) {
            try {
                result.totalRunTime = std::stoi(it->second);
            } catch (...) {
                result.totalRunTime = 0;
            }
        }
    }

    result.ok = true;
    return result;
}

Client::InstanceApplyAuditListResult Client::listAuditInstanceApplies(const std::string& token,
                                                                      int applyType,
                                                                      int pageNo,
                                                                      int pageSize,
                                                                      const std::string& domainCode) {
    InstanceApplyAuditListResult result;
    if (token.empty() || applyType <= 0) {
        result.error = "token/applyType required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"pageSize\":" << pageSize << ","
       << "\"pageNo\":" << pageNo << ","
       << "\"applyType\":" << applyType;
    if (!domainCode.empty()) {
        ss << ",\"domainCode\":\"" << JsonHelper::escapeJsonString(domainCode) << "\"";
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instanceApply/listAudit", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "instanceApply listAudit failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto arr = JsonHelper::parseJsonArray(dataIt->second);
        for (const auto& item : arr) {
            InstanceApplyAuditListItem row;
            auto it = item.find("applyCode");
            if (it != item.end()) row.applyCode = it->second;
            it = item.find("instanceCode");
            if (it != item.end()) row.instanceCode = it->second;
            it = item.find("instanceName");
            if (it != item.end()) row.instanceName = it->second;
            it = item.find("authUserName");
            if (it != item.end()) row.authUserName = it->second;
            it = item.find("userDisplayName");
            if (it != item.end()) row.userDisplayName = it->second;
            it = item.find("fileCode");
            if (it != item.end()) row.fileCode = it->second;
            it = item.find("fileName");
            if (it != item.end()) row.fileName = it->second;
            it = item.find("fileSize");
            if (it != item.end() && !it->second.empty()) {
                try {
                    row.fileSize = std::stoll(it->second);
                } catch (...) {
                    row.fileSize = 0;
                }
            }
            it = item.find("isApproved");
            if (it != item.end() && !it->second.empty()) {
                try {
                    row.isApproved = std::stoi(it->second);
                } catch (...) {
                    row.isApproved = 0;
                }
            }
            it = item.find("applyTime");
            if (it != item.end()) row.applyTime = it->second;

            result.items.push_back(row);
        }
    }

    result.ok = true;
    return result;
}

Client::InstanceApplyFileListResult Client::listInstanceApplyFiles(const std::string& token,
                                                                   const std::string& applyCode,
                                                                   int pageNo,
                                                                   int pageSize) {
    InstanceApplyFileListResult result;
    if (token.empty() || applyCode.empty()) {
        result.error = "token/applyCode required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"pageSize\":" << pageSize << ","
       << "\"pageNo\":" << pageNo << ","
       << "\"applyCode\":\"" << JsonHelper::escapeJsonString(applyCode) << "\""
       << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instanceApply/files", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "instanceApply files failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto arr = JsonHelper::parseJsonArray(dataIt->second);
        for (const auto& item : arr) {
            InstanceApplyFileListItem row;
            auto it = item.find("applyCode");
            if (it != item.end()) row.applyCode = it->second;
            it = item.find("fileCode");
            if (it != item.end()) row.fileCode = it->second;
            it = item.find("fileName");
            if (it != item.end()) row.fileName = it->second;
            it = item.find("fileHash");
            if (it != item.end()) row.fileHash = it->second;
            it = item.find("fileSize");
            if (it != item.end() && !it->second.empty()) {
                try {
                    row.fileSize = std::stoll(it->second);
                } catch (...) {
                    row.fileSize = 0;
                }
            }
            it = item.find("isApproved");
            if (it != item.end() && !it->second.empty()) {
                try {
                    row.isApproved = std::stoi(it->second);
                } catch (...) {
                    row.isApproved = 0;
                }
            }
            it = item.find("approveSign");
            if (it != item.end()) row.approveSign = it->second;
            it = item.find("approveTime");
            if (it != item.end()) row.approveTime = it->second;
            it = item.find("rejectReason");
            if (it != item.end()) row.rejectReason = it->second;

            result.items.push_back(row);
        }
    }

    result.ok = true;
    return result;
}

Client::InstanceApplyCreateResult Client::createInstanceApply(int applyType, const std::string& applyReason,
                                                              const std::string& instanceCode,
                                                              const std::vector<Client::ApplyFile>& files,
                                                              const std::string& token) {
    InstanceApplyCreateResult result;
    result.ok = false;
    if (token.empty() || instanceCode.empty()) {
        result.error = "token/instanceCode required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"applyType\":" << applyType << ","
       << "\"applyReason\":\"" << JsonHelper::escapeJsonString(applyReason) << "\","
       << "\"instanceCode\":\"" << JsonHelper::escapeJsonString(instanceCode) << "\"";

    if (!files.empty()) {
        ss << ",\"instanceApplyFileList\":[";
        for (size_t i = 0; i < files.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& f = files[i];
            ss << "{"
               << "\"fileName\":\"" << JsonHelper::escapeJsonString(f.fileName) << "\","
               << "\"filePath\":\"" << JsonHelper::escapeJsonString(f.filePath) << "\","
               << "\"fileHash\":\"" << JsonHelper::escapeJsonString(f.fileHash) << "\","
               << "\"fileSize\":" << f.fileSize
               << "}";
        }
        ss << "]";
    }

    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instanceApply/create", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "instance apply create failed" : resp.error;
        return result;
    }

    if (!resp.body.empty()) {
        auto parsed = JsonHelper::parseJsonObject(resp.body);
        auto dataIt = parsed.find("data");
        if (dataIt != parsed.end() && !dataIt->second.empty()) {
            auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
            auto codeIt = dataObj.find("applyCode");
            if (codeIt != dataObj.end()) {
                result.applyCode = codeIt->second;
            }
            auto fileListIt = dataObj.find("fileList");
            if (fileListIt != dataObj.end() && !fileListIt->second.empty()) {
                auto list = JsonHelper::parseJsonArray(fileListIt->second);
                for (const auto& item : list) {
                    ApplyFile f;
                    auto itCode = item.find("fileCode");
                    if (itCode != item.end()) f.fileCode = itCode->second;
                    auto itName = item.find("fileName");
                    if (itName != item.end()) f.fileName = itName->second;
                    auto itPath = item.find("filePath");
                    if (itPath != item.end()) f.filePath = itPath->second;
                    auto itHash = item.find("fileHash");
                    if (itHash != item.end()) f.fileHash = itHash->second;
                    result.fileList.push_back(f);
                }
            }
        }
    }

    result.ok = true;
    return result;
}

bool Client::deleteDomainInstance(const std::string& token, const std::string& instanceCode) {
    if (token.empty() || instanceCode.empty()) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"instanceCode\":\"" << JsonHelper::escapeJsonString(instanceCode) << "\"}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instance/delete", ss.str(), {}, headers, "application/json");
    return resp.ok;
}

bool Client::runDomainInstance(const std::string& token, const std::string& instanceCode) {
    if (token.empty() || instanceCode.empty()) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"instanceCode\":\"" << JsonHelper::escapeJsonString(instanceCode) << "\"}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instance/run", ss.str(), {}, headers, "application/json");
    return resp.ok;
}

bool Client::approveInstance(const std::string& token, const std::string& instanceCode, int isApproved,
                             const std::string& encryptedDomainPriKey) {
    if (token.empty() || instanceCode.empty()) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"instanceCode\":\"" << JsonHelper::escapeJsonString(instanceCode)
       << "\",\"isApproved\":" << isApproved;
    if (isApproved == 1 && !encryptedDomainPriKey.empty()) {
        ss << ",\"encryptedDomainPriKey\":\""
           << JsonHelper::escapeJsonString(encryptedDomainPriKey) << "\"";
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instance/approve", ss.str(), {}, headers, "application/json");
    return resp.ok;
}

bool Client::approveInstanceApply(const std::string& token, const std::string& applyCode,
                                  const std::string& fileCode, int isApproved,
                                  const std::string& approveSign,
                                  const std::string& rejectReason) {
    if (token.empty() || applyCode.empty()) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"applyCode\":\"" << JsonHelper::escapeJsonString(applyCode) << "\","
       << "\"fileCode\":\"" << JsonHelper::escapeJsonString(fileCode) << "\","
       << "\"isApproved\":" << isApproved;
    if (!approveSign.empty()) {
        ss << ",\"approveSign\":\"" << JsonHelper::escapeJsonString(approveSign) << "\"";
    }
    if (!rejectReason.empty()) {
        ss << ",\"rejectReason\":\"" << JsonHelper::escapeJsonString(rejectReason) << "\"";
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/instanceApply/approve", ss.str(), {}, headers, "application/json");
    return resp.ok;
}

bool Client::listMessages(const std::string& token,
                          const std::string& recipient,
                          int pageNo,
                          int pageSize,
                          int isRead,
                          int messageType) {
    if (token.empty() || recipient.empty()) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{"
       << "\"pageSize\":" << pageSize << ","
       << "\"pageNo\":" << pageNo;
    if (isRead >= 0) {
        ss << ",\"isRead\":" << isRead;
    }
    if (messageType >= 0) {
        ss << ",\"messageType\":" << messageType;
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/message/list", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        return false;
    }

    Database& db = Database::getInstance();
    if (!db.open()) {
        return false;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt == parsed.end() || dataIt->second.empty()) {
        return true;
    }

    auto items = JsonHelper::parseJsonArray(dataIt->second);
    for (const auto& item : items) {
        auto codeIt = item.find("messageCode");
        if (codeIt == item.end() || codeIt->second.empty()) {
            continue;
        }

        Message msg;
        msg.recipient = recipient;
        msg.messageCode = codeIt->second;

        auto fieldIt = item.find("message");
        if (fieldIt != item.end()) {
            msg.content = fieldIt->second;
        }

        fieldIt = item.find("isRead");
        if (fieldIt != item.end()) {
            msg.read = (fieldIt->second == "1" || fieldIt->second == "true");
        }

        fieldIt = item.find("createTime");
        if (fieldIt != item.end()) {
            msg.createdAt = fieldIt->second;
        }

        fieldIt = item.find("extInfo");
        if (fieldIt != item.end()) {
            msg.extraInfo = fieldIt->second;
        }

        if (!db.addMessage(msg)) {
            return false;
        }
    }

    return true;
}

bool Client::updateMessage(const std::string& token,
                           const std::string& messageCode,
                           int isRead,
                           int isDeleted) {
    if (token.empty() || messageCode.empty()) return false;
    if (isRead < 0 && isDeleted < 0) return false;

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{";
    bool first = true;
    auto addField = [&](const std::string& key, const std::string& value) {
        if (!first) ss << ",";
        ss << "\"" << key << "\":\"" << JsonHelper::escapeJsonString(value) << "\"";
        first = false;
    };
    auto addNumber = [&](const std::string& key, long long value) {
        if (!first) ss << ",";
        ss << "\"" << key << "\":" << value;
        first = false;
    };

    addField("messageCode", messageCode);
    if (isRead >= 0) {
        addNumber("isRead", isRead);
    }
    if (isDeleted >= 0) {
        addNumber("isDeleted", isDeleted);
    }
    ss << "}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/message/update", ss.str(), {}, headers, "application/json");
    return resp.ok;
}

// Sync API implementations
Client::SyncSessionResult Client::createSyncSession(const std::string& account, const std::string& deviceId) {
    SyncSessionResult result;
    result.ok = false;
    
    if (account.empty() || deviceId.empty()) {
        result.error = "account and deviceId required";
        return result;
    }
    
    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"account\":\"" << JsonHelper::escapeJsonString(account)
       << "\",\"deviceId\":\"" << JsonHelper::escapeJsonString(deviceId) << "\"}";
    
    auto resp = request("POST", "/api/sync/session", ss.str());
    if (!resp.ok) {
        result.error = resp.error.empty() ? "sync session failed" : resp.error;
        return result;
    }
    
    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto tokenIt = dataObj.find("sessionToken");
        if (tokenIt != dataObj.end()) {
            result.sessionToken = tokenIt->second;
        }
    }
    
    result.ok = true;
    return result;
}

Client::SyncPushResult Client::syncPush(const std::string& account, const std::string& deviceId,
                                        const std::string& sessionToken,
                                        const std::vector<SyncOutboxEntry>& mutations) {
    SyncPushResult result;
    result.ok = false;
    result.latestSeq = 0;
    
    if (account.empty()) {
        result.error = "account required";
        return result;
    }
    
    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"account\":\"" << JsonHelper::escapeJsonString(account)
       << "\",\"deviceId\":\"" << JsonHelper::escapeJsonString(deviceId)
       << "\",\"sessionToken\":\"" << JsonHelper::escapeJsonString(sessionToken)
       << "\",\"mutations\":[";
    
    for (size_t i = 0; i < mutations.size(); ++i) {
        const auto& m = mutations[i];
        if (i > 0) ss << ",";
        ss << "{\"mutationId\":\"" << JsonHelper::escapeJsonString(m.mutationId)
           << "\",\"entityType\":\"" << JsonHelper::escapeJsonString(m.entityType)
           << "\",\"entityId\":\"" << JsonHelper::escapeJsonString(m.entityId)
           << "\",\"op\":\"" << JsonHelper::escapeJsonString(m.op)
           << "\",\"baseVersion\":" << m.baseVersion
           << ",\"payload\":" << (m.payload.empty() ? "{}" : m.payload) << "}";
    }
    ss << "]}";
    
    auto resp = request("POST", "/api/sync/push", ss.str());
    if (!resp.ok) {
        result.error = resp.error.empty() ? "sync push failed" : resp.error;
        return result;
    }
    
    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto seqIt = dataObj.find("latestSeq");
        if (seqIt != dataObj.end()) {
            try {
                result.latestSeq = std::stoll(seqIt->second);
            } catch (...) {}
        }
        auto resultsIt = dataObj.find("results");
        if (resultsIt != dataObj.end()) {
            result.results = JsonHelper::parseJsonArray(resultsIt->second);
        }
    }
    
    result.ok = true;
    return result;
}

Client::SyncPullResult Client::syncPull(const std::string& account, const std::string& deviceId,
                                        const std::string& sessionToken, int64_t sinceSeq, int limit) {
    SyncPullResult result;
    result.ok = false;
    result.latestSeq = 0;
    
    if (account.empty()) {
        result.error = "account required";
        return result;
    }
    
    std::vector<std::pair<std::string, std::string>> query;
    query.push_back({"account", account});
    query.push_back({"deviceId", deviceId});
    query.push_back({"sessionToken", sessionToken});
    query.push_back({"sinceSeq", std::to_string(sinceSeq)});
    query.push_back({"limit", std::to_string(limit)});
    
    auto resp = request("GET", "/api/sync/pull", "", query);
    if (!resp.ok) {
        result.error = resp.error.empty() ? "sync pull failed" : resp.error;
        return result;
    }
    
    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto seqIt = dataObj.find("latestSeq");
        if (seqIt != dataObj.end()) {
            try {
                result.latestSeq = std::stoll(seqIt->second);
            } catch (...) {}
        }
        auto changesIt = dataObj.find("changes");
        if (changesIt != dataObj.end()) {
            result.changes = JsonHelper::parseJsonArray(changesIt->second);
        }
    }
    
    result.ok = true;
    return result;
}

Client::UserLoginResult Client::userLogin(const std::string& code) {
    UserLoginResult result;
    result.ok = false;
    if (code.empty()) {
        result.error = "code required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"code\":\"" << JsonHelper::escapeJsonString(code) << "\"}";

    auto resp = request("POST", "/api/user/login/callback", ss.str());
    if (!resp.ok) {
        result.error = resp.error.empty() ? "user login failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto tokenIt = dataObj.find("token");
        if (tokenIt != dataObj.end()) {
            result.token = tokenIt->second;
        }
        auto refreshIt = dataObj.find("refreshToken");
        if (refreshIt != dataObj.end()) {
            result.refreshToken = refreshIt->second;
        }
    }

    result.ok = true;
    return result;
}

Client::UserInfoResult Client::userInfo(const std::string& token) {
    UserInfoResult result;
    result.ok = false;
    if (token.empty()) {
        result.error = "token required";
        return result;
    }

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/user/info", "{}", {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "user info failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto getField = [&dataObj](const std::string& key) -> std::string {
            auto it = dataObj.find(key);
            return it != dataObj.end() ? it->second : "";
        };
        result.info.authUserId = getField("authUserId");
        result.info.userName = getField("userName");
        result.info.authUserName = getField("authUserName");
        result.info.userDisplayName = getField("userDisplayName");
        result.info.phone = getField("phone");
        result.info.email = getField("email");
        result.info.avatar = getField("avatar");
        result.info.lastLoginTime = getField("lastLoginTime");
        std::string isSetPassword = getField("isSetPassword");
        if (!isSetPassword.empty()) {
            result.info.isSetPassword = (isSetPassword == "true" || isSetPassword == "1");
        }
    }

    result.ok = true;
    return result;
}

Client::UserSearchResult Client::userSearch(const std::string& token, const std::string& userName) {
    UserSearchResult result;
    result.ok = false;
    if (token.empty()) {
        result.error = "token required";
        return result;
    }
    if (userName.empty()) {
        result.error = "userName required";
        return result;
    }

    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "{\"userName\":\"" << JsonHelper::escapeJsonString(userName) << "\"}";

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/user/searchUserByName", ss.str(), {}, headers, "application/json");
    if (!resp.ok) {
        result.error = resp.error.empty() ? "user search failed" : resp.error;
        return result;
    }

    auto parsed = JsonHelper::parseJsonObject(resp.body);
    auto dataIt = parsed.find("data");
    if (dataIt != parsed.end() && !dataIt->second.empty()) {
        auto dataObj = JsonHelper::parseJsonObject(dataIt->second);
        auto getField = [&dataObj](const std::string& key) -> std::string {
            auto it = dataObj.find(key);
            return it != dataObj.end() ? it->second : "";
        };
        std::string exist = getField("exist");
        result.info.exist = (exist == "true" || exist == "1");
        result.info.authUserId = getField("authUserId");
        result.info.authUserName = getField("authUserName");
        result.info.userDisplayName = getField("userDisplayName");
    }

    result.ok = true;
    return result;
}

bool Client::userLogout(const std::string& token) {
    if (token.empty()) {
        return false;
    }

    std::vector<std::pair<std::string, std::string>> headers;
    headers.push_back({"token", token});
    auto resp = requestWithHeaders("POST", "/api/user/logout", "{}", {}, headers, "application/json");
    return resp.ok;
}

} // namespace ApiClient
