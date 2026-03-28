#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_H_

#include <map>
#include <string>
#include <vector>

#include "db/database.h"

namespace api_client {

class Client {
 public:
  static Client& Instance();

  bool Enabled() const;
  const std::string& BaseUrl() const;
  bool OpenBaoEncryptText(const std::string& token, const std::string& plaintext,
                          std::string& ciphertext, std::string& error);
  bool OpenBaoDecryptText(const std::string& token, const std::string& ciphertext,
                          std::string& plaintext, std::string& error);

  struct BackendResultMeta {
    int result_code = 0;
    std::string result_desc;

    bool IsAccountArrearsBlock() const { return result_code == 602; }
  };

  struct DomainCreateResult {
    bool ok = false;
    std::string error;
    BackendResultMeta backend_result;
    std::string domain_code;
  };

  struct DomainListItem {
    std::string domain_code;
    std::string domain_name;
    std::string domain_public_key;
    std::string domain_private_key;
    int domain_status = -1;
    int audit_count = 0;
  };

  struct DomainListResult {
    bool ok;
    std::string error;
    std::vector<DomainListItem> domains;
  };

  struct DomainDetailResult {
    bool ok = false;
    std::string error;
    int result_code = 0;
    std::string result_desc;
    std::string domain_code;
    std::string domain_name;
    std::string domain_public_key;
    int domain_status = -1;
    std::string remarks;
    std::string auth_user_id;
    std::string auth_user_name;
    std::string user_display_name;
    int pay_type = 0;
    std::string create_time;
    std::vector<VisibleUser> visible_users;
  };

  struct ApplyFile {
    std::string file_code;
    std::string file_name;
    std::string file_path;
    std::string file_hash;
    long long file_size = 0;
    int is_master = -1;
  };

  struct InstanceCreateResult {
    bool ok = false;
    std::string error;
    BackendResultMeta backend_result;
    std::string instance_code;
    std::vector<ApplyFile> file_list;
  };

  struct InstanceApplyCreateResult {
    bool ok = false;
    std::string error;
    BackendResultMeta backend_result;
    std::string apply_code;
    std::vector<ApplyFile> file_list;
  };

  struct InstanceApplyAuditListItem {
    std::string apply_code;
    std::string instance_code;
    std::string instance_name;
    std::string auth_user_id;
    std::string auth_user_name;
    std::string user_display_name;
    std::string file_code;
    std::string file_name;
    long long file_size = 0;
    int is_approved = 0;
    std::string apply_time;
  };

  struct InstanceApplyAuditListResult {
    bool ok = false;
    std::string error;
    std::vector<InstanceApplyAuditListItem> items;
  };

  struct InstanceApplyListItem {
    std::string apply_code;
    std::string instance_code;
    std::string instance_name;
    std::string auth_user_id;
    std::string auth_user_name;
    std::string user_display_name;
    std::string file_code;
    std::string file_name;
    long long file_size = 0;
    int is_approved = 0;
    std::string apply_time;
  };

  struct InstanceApplyListResult {
    bool ok = false;
    std::string error;
    std::vector<InstanceApplyListItem> items;
  };

  struct InstanceApplyFileListItem {
    std::string apply_code;
    std::string file_code;
    std::string file_name;
    std::string file_hash;
    long long file_size = 0;
    int is_approved = 0;
    std::string approve_sign;
    std::string approve_time;
    std::string reject_reason;
  };

  struct InstanceApplyFileListResult {
    bool ok = false;
    std::string error;
    std::vector<InstanceApplyFileListItem> items;
  };

  struct InstanceListItem {
    std::string instance_code;
    std::string instance_name;
    std::string domain_code;
    std::string domain_name;
    std::string auth_user_id;
    std::string user_display_name;
    std::string auth_user_name;
    int instance_status = -1;
    long long volume_size = 0;
    std::string create_time;
  };

  struct InstanceListResult {
    bool ok;
    std::string error;
    std::vector<InstanceListItem> instances;
  };

  struct InstanceDetailResult {
    bool ok = false;
    std::string error;
    int result_code = 0;
    std::string result_desc;
    InstanceListItem instance;
    std::string extra;
    int total_run_time = 0;
  };

  DomainCreateResult CreateDomain(const Domain& domain, const std::vector<VisibleUser>& users,
                                  const std::string& token,
                                  const std::string& encrypted_domain_private_key);
  DomainListResult ListDomains(const std::string& token, int page_no = 1, int page_size = -1,
                               int creator_type = 0);
  DomainDetailResult DetailDomainInfo(const std::string& token, const std::string& domain_code);
  bool DetailDomain(const std::string& token, const std::string& domain_code);
  bool DisableDomain(const std::string& token, const std::string& domain_code,
                     BackendResultMeta* backend_result = nullptr);
  bool UpdateDomainRemarks(const std::string& token, const std::string& domain_code,
                           const std::string& remarks, BackendResultMeta* backend_result = nullptr,
                           std::string* error = nullptr);
  bool UpdateDomainVisibleUsers(const std::string& token, const std::string& domain_code,
                                const std::vector<VisibleUser>& users,
                                BackendResultMeta* backend_result = nullptr,
                                std::string* error = nullptr);

  InstanceCreateResult CreateDomainInstance(const DomainInstance& instance,
                                            const std::vector<ApplyFile>& files,
                                            const std::string& token,
                                            const std::string& domain_code);
  InstanceListResult ListDomainInstances(const std::string& token, const std::string& domain_code,
                                         int page_no = 1, int page_size = -1);
  InstanceListResult ListAuditDomainInstances(const std::string& token, int page_no = 1,
                                              int page_size = -1,
                                              const std::string& domain_code = "");
  InstanceDetailResult DetailDomainInstance(const std::string& token,
                                            const std::string& instance_code);
  InstanceApplyAuditListResult ListAuditInstanceApplies(const std::string& token, int apply_type,
                                                        int page_no = 1, int page_size = -1,
                                                        const std::string& domain_code = "");
  InstanceApplyListResult ListInstanceApplies(const std::string& token, int apply_type,
                                              const std::string& domain_code, int page_no = 1,
                                              int page_size = -1,
                                              const std::string& instance_code = "");
  InstanceApplyFileListResult ListInstanceApplyFiles(const std::string& token,
                                                     const std::string& apply_code, int page_no = 1,
                                                     int page_size = -1);
  InstanceApplyCreateResult CreateInstanceApply(int apply_type, const std::string& apply_reason,
                                                const std::string& instance_code,
                                                const std::vector<ApplyFile>& files,
                                                const std::string& token);
  bool RemoveInstanceApplyWhitelist(const std::string& token, const std::string& apply_code,
                                    const std::string& file_code,
                                    BackendResultMeta* backend_result = nullptr);
  bool DeleteDomainInstance(const std::string& token, const std::string& instance_code,
                            BackendResultMeta* backend_result = nullptr);
  bool RunDomainInstance(const std::string& token, const std::string& instance_code,
                         BackendResultMeta* backend_result = nullptr);
  bool ApproveInstance(const std::string& token, const std::string& instance_code, int is_approved,
                       const std::string& encrypted_domain_pri_key = "",
                       BackendResultMeta* backend_result = nullptr);
  bool ApproveInstanceApply(const std::string& token, const std::string& apply_code,
                            const std::string& file_code, int is_approved,
                            const std::string& approve_sign, const std::string& reject_reason,
                            BackendResultMeta* backend_result = nullptr);
  bool ListMessages(const std::string& token, const std::string& recipient, int page_no = 1,
                    int page_size = 10, int is_read = -1, int message_type = -1);

  // POST /message/update: update read/deleted status by messageCode.
  // Use -1 to omit a field (leave unchanged).
  bool UpdateMessage(const std::string& token, const std::string& message_code,
                     int is_read /* 0/1 or -1 */, int is_deleted /* 0/1 or -1 */);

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

 private:
  Client();

  struct ApiResponse {
    bool ok = false;
    long http_code = 0;
    std::string body;
    std::string error;
    BackendResultMeta backend_result;
  };

  ApiResponse Request(const std::string& method, const std::string& endpoint,
                      const std::string& body = "",
                      const std::vector<std::pair<std::string, std::string>>& query = {});
  ApiResponse RequestWithHeaders(const std::string& method, const std::string& endpoint,
                                 const std::string& body,
                                 const std::vector<std::pair<std::string, std::string>>& query,
                                 const std::vector<std::pair<std::string, std::string>>& headers,
                                 const std::string& content_type);
  ApiResponse HandleLocalUserInfoRequest(
      const std::vector<std::pair<std::string, std::string>>& headers);
  ApiResponse HandleLocalUserSearchRequest(
      const std::string& body, const std::vector<std::pair<std::string, std::string>>& headers);
  bool IsResponseSuccess(const ApiResponse& response) const;
  std::string BuildUrl(const std::string& endpoint,
                       const std::vector<std::pair<std::string, std::string>>& query,
                       void* curl_handle) const;

  std::string base_url_;
  bool enabled_;
};

}  // namespace api_client

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_H_
