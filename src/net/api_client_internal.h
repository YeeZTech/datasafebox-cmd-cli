#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_INTERNAL_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_INTERNAL_H_

#include <initializer_list>
#include <map>
#include <string>

#include "api_client.h"
#include "http_client_internal.h"

namespace api_client {
namespace internal {

std::string GetHeaderValue(const HeaderList& headers, const std::string& key);
bool ShouldLogBackendResponse(const std::string& endpoint);
Client::BackendResultMeta ParseBackendResultMeta(const std::string& body);
bool MaybeUseMockArrearsCheckResult(Client::BackendResultMeta* backend_result, bool* ok,
                                    std::string* error);
void AssignBackendResultMeta(const Client::BackendResultMeta& meta, Client::BackendResultMeta* out);
std::string ExtractApiErrorMessage(const std::string& body);
std::string GetMeaningfulJsonField(const std::map<std::string, std::string>& obj,
                                   std::initializer_list<const char*> keys);
int ReadIntField(const std::map<std::string, std::string>& obj, const std::string& key,
                 int default_value = 0);
long long ReadLongLongField(const std::map<std::string, std::string>& obj, const std::string& key,
                            long long default_value = 0);
void CacheUserIdentity(const std::string& auth_user_id, const std::string& auth_user_name,
                       const std::string& username = "", const std::string& phone = "",
                       const std::string& email = "", const std::string& avatar = "",
                       const std::string& last_login_time = "");
bool ResolveAuthUserNameFromCache(const std::string& auth_user_id, std::string& auth_user_name);

}  // namespace internal
}  // namespace api_client

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_INTERNAL_H_
