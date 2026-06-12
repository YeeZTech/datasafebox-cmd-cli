#include "services/instance_extra.h"

#include <map>
#include <sstream>

#include "utils/json_helper.h"
#include "utils/utils.h"

namespace services {
namespace {

const char* kTrammelDomainIdKey = "trammel_domain_id";
const char* kForwardedSkeyKey = "forwarded_skey";

std::string BuildSimpleJsonObject(const std::map<std::string, std::string>& kv) {
  std::stringstream ss;
  ss << "{";
  bool first = true;
  for (const auto& item : kv) {
    if (!first) {
      ss << ",";
    }
    first = false;
    ss << "\"" << json_helper::EscapeJsonString(item.first) << "\":"
       << "\"" << json_helper::EscapeJsonString(item.second) << "\"";
  }
  ss << "}";
  return ss.str();
}

}  // namespace

int ParseTrammelDomainId(const std::string& extra) {
  if (extra.empty()) {
    return 0;
  }
  auto obj = json_helper::ParseJsonObject(extra);
  auto it = obj.find(kTrammelDomainIdKey);
  if (it == obj.end() || it->second.empty()) {
    return 0;
  }
  int domain_id = 0;
  return utils::TryParseInt(it->second, &domain_id) ? domain_id : 0;
}

std::string WithTrammelDomainId(const std::string& extra, int domain_id) {
  std::map<std::string, std::string> obj;
  if (!extra.empty()) {
    obj = json_helper::ParseJsonObject(extra);
  }
  obj[kTrammelDomainIdKey] = std::to_string(domain_id);
  return BuildSimpleJsonObject(obj);
}

std::string WithForwardedSkey(const std::string& extra, const std::string& forwarded_skey) {
  std::map<std::string, std::string> obj;
  if (!extra.empty()) {
    obj = json_helper::ParseJsonObject(extra);
  }
  obj[kForwardedSkeyKey] = forwarded_skey;
  return BuildSimpleJsonObject(obj);
}

std::string BuildAclJson(const std::vector<api_client::Client::ApplyFile>& files) {
  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "[";
  for (size_t i = 0; i < files.size(); ++i) {
    if (i > 0) {
      ss << ",";
    }
    const auto& f = files[i];
    ss << "{"
       << "\"file_code\":\"" << json_helper::EscapeJsonString(f.file_code) << "\","
       << "\"file_name\":\"" << json_helper::EscapeJsonString(f.file_name) << "\","
       << "\"file_path\":\"" << json_helper::EscapeJsonString(f.file_path) << "\","
       << "\"file_hash\":\"" << json_helper::EscapeJsonString(f.file_hash) << "\","
       << "\"file_size\":" << f.file_size << ","
       << "\"is_master\":" << f.is_master << "}";
  }
  ss << "]";
  return ss.str();
}

std::vector<api_client::Client::ApplyFile> ParseAclFiles(const std::string& acl_json) {
  std::vector<api_client::Client::ApplyFile> files;
  if (acl_json.empty()) {
    return files;
  }
  auto items = json_helper::ParseJsonArray(acl_json);
  for (const auto& item : items) {
    api_client::Client::ApplyFile f;
    auto it_code = item.find("file_code");
    if (it_code != item.end()) {
      f.file_code = it_code->second;
    }
    auto it_name = item.find("file_name");
    if (it_name != item.end()) {
      f.file_name = it_name->second;
    }
    auto it_path = item.find("file_path");
    if (it_path != item.end()) {
      f.file_path = it_path->second;
    }
    auto it_hash = item.find("file_hash");
    if (it_hash != item.end()) {
      f.file_hash = it_hash->second;
    }
    auto it_size = item.find("file_size");
    if (it_size != item.end() && !it_size->second.empty()) {
      long long file_size = 0;
      if (utils::TryParseLongLong(it_size->second, &file_size)) {
        f.file_size = file_size;
      }
    }
    auto it_master = item.find("is_master");
    if (it_master != item.end() && !it_master->second.empty()) {
      int is_master = -1;
      if (utils::TryParseInt(it_master->second, &is_master)) {
        f.is_master = is_master;
      }
    }
    if (!f.file_path.empty()) {
      files.push_back(f);
    }
  }
  return files;
}

}  // namespace services
