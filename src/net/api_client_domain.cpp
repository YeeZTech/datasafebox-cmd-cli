#include <locale>
#include <sstream>

#include "api_client_internal.h"
#include "utils/json_helper.h"

namespace api_client {

using internal::AssignBackendResultMeta;
using internal::CacheUserIdentity;
using internal::GetMeaningfulJsonField;
using internal::ReadIntField;
using internal::ResolveAuthUserNameFromCache;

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
      auto pri_key_it = item.find("domainPriKey");
      if (pri_key_it != item.end()) row.domain_private_key = pri_key_it->second;
      row.domain_status = ReadIntField(item, "domainStatus", -1);
      row.audit_count = ReadIntField(item, "auditCount", 0);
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
    result.auth_user_name =
        GetMeaningfulJsonField(data_obj, {"authUserName", "userName", "casdoorName", "name"});
    result.user_display_name = GetMeaningfulJsonField(data_obj, {"userDisplayName", "displayName"});
    CacheUserIdentity(result.auth_user_id, result.auth_user_name, result.user_display_name);
    it = data_obj.find("createTime");
    if (it != data_obj.end()) result.create_time = it->second;
    result.domain_status = ReadIntField(data_obj, "domainStatus", -1);
    result.pay_type = ReadIntField(data_obj, "payType", 0);
    it = data_obj.find("visibleUsers");
    if (it != data_obj.end() && !it->second.empty()) {
      auto users = json_helper::ParseJsonArray(it->second);
      for (const auto& user_obj : users) {
        VisibleUser user;
        user.auth_user_id = GetMeaningfulJsonField(user_obj, {"authUserId", "casdoorId"});
        if (user.auth_user_id.empty()) {
          continue;
        }
        CacheUserIdentity(
            user.auth_user_id,
            GetMeaningfulJsonField(user_obj, {"authUserName", "userName", "casdoorName", "name"}),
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
                                 const std::string& remarks, BackendResultMeta* backend_result,
                                 std::string* error) {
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

}  // namespace api_client
