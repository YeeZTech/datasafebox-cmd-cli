#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_
#error "Include net/api_client.h instead of net/api_client_instance.h directly."
#else
#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_INSTANCE_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_INSTANCE_H_

// Instance- and message-related public declarations for api_client::Client.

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
  std::string file_path;
  std::string file_hash;
  long long file_size = 0;
  int is_master = -1;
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
  std::string encrypted_domain_pri_key;
  std::string extra;
  int total_run_time = 0;
};

struct MessageListItem {
  std::string message_code;
  std::string content;
  bool read = false;
  std::string created_at;
  std::string extra_info;
};

struct MessageListResult {
  bool ok = false;
  std::string error;
  std::vector<MessageListItem> items;
  int total_count = 0;
  int total_pages = 0;
  int page_no = 1;
  int page_size = 10;
};

InstanceCreateResult CreateDomainInstance(const DomainInstance& instance,
                                          const std::vector<ApplyFile>& files,
                                          const std::string& token, const std::string& domain_code);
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
MessageListResult ListMessages(const std::string& token, const std::string& recipient,
                               int page_no = 1, int page_size = 10, int is_read = -1,
                               int message_type = -1);

// POST /message/update: update read/deleted status by messageCode.
// Use -1 to omit a field (leave unchanged).
bool UpdateMessage(const std::string& token, const std::string& message_code,
                   int is_read /* 0/1 or -1 */, int is_deleted /* 0/1 or -1 */);

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_INSTANCE_H_
#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_
