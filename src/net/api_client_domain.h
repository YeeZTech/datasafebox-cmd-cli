#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_
#error "Include net/api_client.h instead of net/api_client_domain.h directly."
#else
#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_DOMAIN_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_DOMAIN_H_

// Domain-related public declarations for api_client::Client.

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

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_DOMAIN_H_
#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_
