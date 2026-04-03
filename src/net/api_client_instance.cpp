#include <locale>
#include <sstream>

#include "api_client_internal.h"
#include "utils/json_helper.h"

namespace api_client {

using internal::AssignBackendResultMeta;
using internal::CacheUserIdentity;
using internal::GetMeaningfulJsonField;
using internal::ReadIntField;
using internal::ReadLongLongField;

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
      row.instance_status = ReadIntField(item, "instanceStatus", -1);
      row.volume_size = ReadLongLongField(item, "volumnSize", 0);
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
      row.instance_status = ReadIntField(item, "instanceStatus", -1);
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
    result.instance.instance_status = ReadIntField(item, "instanceStatus", -1);
    result.instance.volume_size = ReadLongLongField(item, "volumnSize", 0);
    it = item.find("createTime");
    if (it != item.end()) result.instance.create_time = it->second;
    it = item.find("encryptedDomainPriKey");
    if (it != item.end()) result.encrypted_domain_pri_key = it->second;
    it = item.find("extra");
    if (it != item.end()) result.extra = it->second;
    result.total_run_time = ReadIntField(item, "totalRunTime", 0);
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
      row.file_size = ReadLongLongField(item, "fileSize", 0);
      row.is_approved = ReadIntField(item, "isApproved", 0);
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
      row.file_size = ReadLongLongField(item, "fileSize", 0);
      row.is_approved = ReadIntField(item, "isApproved", 0);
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
      it = item.find("filePath");
      if (it != item.end()) row.file_path = it->second;
      it = item.find("fileHash");
      if (it != item.end()) row.file_hash = it->second;
      row.file_size = ReadLongLongField(item, "fileSize", 0);
      row.is_master = ReadIntField(item, "isMaster", -1);
      row.is_approved = ReadIntField(item, "isApproved", 0);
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
                                  const std::string& approve_sign, const std::string& reject_reason,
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

Client::MessageListResult Client::ListMessages(const std::string& token,
                                               const std::string& recipient, int page_no,
                                               int page_size, int is_read, int message_type) {
  MessageListResult result;
  result.page_no = page_no;
  result.page_size = page_size;
  if (token.empty() || recipient.empty()) {
    result.error = "token/recipient required";
    return result;
  }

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
    result.error = resp.error.empty() ? "message list failed" : resp.error;
    return result;
  }

  auto parsed = json_helper::ParseJsonObject(resp.body);
  auto page_it = parsed.find("page");
  if (page_it != parsed.end() && !page_it->second.empty()) {
    auto page_obj = json_helper::ParseJsonObject(page_it->second);
    int page_value = ReadIntField(page_obj, "pageNo", 0);
    if (page_value > 0) {
      result.page_no = page_value;
    }
    page_value = ReadIntField(page_obj, "pageSize", 0);
    if (page_value > 0) {
      result.page_size = page_value;
    }
    page_value = ReadIntField(page_obj, "count", -1);
    if (page_value >= 0) {
      result.total_count = page_value;
    }
    page_value = ReadIntField(page_obj, "totalPage", -1);
    if (page_value >= 0) {
      result.total_pages = page_value;
    }
  }

  auto data_it = parsed.find("data");
  if (data_it != parsed.end() && !data_it->second.empty()) {
    auto items = json_helper::ParseJsonArray(data_it->second);
    for (const auto& item : items) {
      auto code_it = item.find("messageCode");
      if (code_it == item.end() || code_it->second.empty()) {
        continue;
      }

      MessageListItem row;
      row.message_code = code_it->second;

      auto field_it = item.find("message");
      if (field_it != item.end()) {
        row.content = field_it->second;
      }

      field_it = item.find("isRead");
      if (field_it != item.end()) {
        row.read = (field_it->second == "1" || field_it->second == "true");
      }

      field_it = item.find("createTime");
      if (field_it != item.end()) {
        row.created_at = field_it->second;
      }

      field_it = item.find("extInfo");
      if (field_it != item.end()) {
        row.extra_info = field_it->second;
      }

      result.items.push_back(row);
    }
  }

  if (result.total_count < 0) {
    result.total_count = 0;
  }
  if (result.total_count == 0 && !result.items.empty()) {
    result.total_count = static_cast<int>(result.items.size());
  }
  if (result.page_no <= 0) {
    result.page_no = page_no;
  }
  if (result.page_size <= 0) {
    result.page_size = page_size;
  }
  if (result.total_pages <= 0) {
    if (result.total_count > 0 && result.page_size > 0) {
      result.total_pages = (result.total_count + result.page_size - 1) / result.page_size;
    } else if (!result.items.empty()) {
      result.total_pages = 1;
    }
  }

  Database& db = Database::GetInstance();
  if (!result.items.empty()) {
    if (!db.IsOpen() && !db.Open()) {
      result.error = "message cache open failed";
      return result;
    }

    for (const auto& item : result.items) {
      Message msg;
      msg.recipient = recipient;
      msg.message_code = item.message_code;
      msg.content = item.content;
      msg.read = item.read;
      msg.created_at = item.created_at;
      msg.extra_info = item.extra_info;
      if (!db.AddMessage(msg)) {
        result.error = "message cache update failed";
        return result;
      }
    }
  }

  result.ok = true;
  return result;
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

}  // namespace api_client
