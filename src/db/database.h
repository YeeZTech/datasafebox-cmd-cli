#ifndef DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_H_
#define DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

struct User {
  std::string username;
  std::string password;
  std::string created_at;
  std::string token;
  std::string refresh_token;
  std::string auth_user_id;
  std::string auth_user_name;
  std::string phone;
  std::string email;
  std::string avatar;
  std::string last_login_time;
  bool is_set_password = false;
};

struct FileItem {
  std::string file_code;
  std::string file_name;
  std::string file_path;
  std::string file_hash;
  std::string approve_sig;
  std::string status;
  long long file_size = 0;
  int is_master = -1;
  bool kernel_submitted = false;
};

struct Audit {
  std::string apply_code;
  int apply_type = 0;
  std::string instance_code;
  std::string domain_code;
  std::string applicant;
  int file_count = 0;
  long long total_file_size = 0;
  std::string status;
  std::string apply_time;
  std::string reason;
  std::vector<FileItem> file_items;
};

struct DomainInstance {
  std::string instance_code;
  std::string domain_code;
  std::string status;
  std::string name;
  std::string creator;
  std::string disk_partition;
  std::string created_at;
  std::string volume_id;
  long long volume_size = 0;
  std::string auth_file;
  std::string acl;
  std::string extra;
  std::vector<Audit> audits;
  std::vector<std::string> whitelist;
};

struct VisibleUser {
  std::string domain_code;
  std::string auth_user_id;
};

struct Domain {
  std::string domain_code;
  std::string name;
  std::string creator;
  std::string status;
  std::string payer;
  std::string description;
  std::string public_key;
  std::string private_key;
  std::string created_at;
  std::string updated_at;
  std::vector<VisibleUser> visible_users;
  std::vector<DomainInstance> instances;
  std::vector<Audit> audits;
};

struct Message {
  std::string recipient;
  std::string message_code;
  std::string content;
  bool read = false;
  std::string created_at;
  std::string extra_info;
};

class Database {
 public:
  static Database& GetInstance();

  bool Open();
  bool OpenForAuthUserId(const std::string& auth_user_id);
  void Close();
  bool IsOpen() const;

  // Initialize database tables
  bool InitTables();

  // User operations
  bool RegisterUser(const std::string& username, const std::string& password);
  std::unique_ptr<User> LoginUser(const std::string& username, const std::string& password);
  std::unique_ptr<User> GetUserByUsername(const std::string& username);
  std::unique_ptr<User> GetUserByAuthUserId(const std::string& auth_user_id);
  std::vector<User> FindUsersByName(const std::string& name);
  bool UserExists(const std::string& username);
  bool UpdateUserTokens(const std::string& username, const std::string& token,
                        const std::string& refresh_token);
  bool UpdateUserTokensByAuthUserId(const std::string& auth_user_id, const std::string& token,
                                    const std::string& refresh_token);
  bool UpdateUserInfo(const std::string& username, const User& user);
  bool UpsertUserByAuthUserId(const User& user);
  std::string ResolveUserDisplayName(const std::string& auth_user_id);

  // Session management
  bool SaveSession(const std::string& username);
  std::string LoadSession();
  bool ClearSession();

  // Domain operations
  bool AddDomain(const Domain& domain);
  bool UpsertDomainCache(const Domain& domain);
  bool UpdateDomain(const std::string& identifier, const Domain& domain);
  bool RemoveDomain(const std::string& identifier);
  std::vector<Domain> GetDomains(const std::string& status_filter = "");
  bool DomainNameExists(const std::string& name);
  std::unique_ptr<Domain> FindDomainByIdentifier(const std::string& identifier,
                                                 std::string* error = nullptr);
  std::unique_ptr<Domain> GetDomain(const std::string& identifier);
  bool UpdateDomainStatus(const std::string& identifier, const std::string& status);
  bool UpdateDomainStatusAndDescription(const std::string& identifier, const std::string& status,
                                        const std::string& description);

  // Instance operations
  bool SaveDomainInstance(DomainInstance& detail);
  bool UpdateDomainInstanceAuthFileAndAclByCode(const std::string& instance_code,
                                                const std::string& auth_file,
                                                const std::string& acl);
  std::unique_ptr<DomainInstance> GetDomainInstance(const std::string& identifier,
                                                    std::string* error = nullptr);
  std::vector<DomainInstance> GetDomainInstances(const std::string& domain_code = "",
                                                 const std::string& status_filter = "");
  bool IsVolumeIdUsed(const std::string& volume_id, bool* query_ok = nullptr);
  std::string GetInstanceCodeByVolumeId(const std::string& volume_id);
  std::string GetDiskPartitionByVolumeId(const std::string& volume_id);
  bool UpdateInstanceStatusByCode(const std::string& instance_code, const std::string& status);
  bool DeleteInstanceByCode(const std::string& instance_code);

  // Audit operations
  bool CreateAudit(Audit& audit);
  std::unique_ptr<Audit> GetAuditByApplyCode(const std::string& apply_code);
  std::vector<Audit> GetAudits(const std::string& instance_code = "", int apply_type = -1);
  bool UpdateAuditStatusByApplyCode(const std::string& apply_code, const std::string& status);
  bool UpdateAuditFileItemsByApplyCode(const std::string& apply_code,
                                       const std::vector<FileItem>& items);
  std::vector<Audit> GetPendingAudits(const std::string& domain_code = "");

  // Message operations
  bool AddMessage(const Message& message);
  std::vector<Message> GetMessages(const std::string& recipient, const std::string& filter = "all");
  std::unique_ptr<Message> GetMessageByCode(const std::string& recipient,
                                            const std::string& message_code);
  std::unique_ptr<Message> GetMessageByCode(const std::string& message_code);
  bool MarkMessageAsReadByCode(const std::string& message_code);
  int MarkAllMessagesAsRead(const std::string& recipient);
  bool DeleteMessageByCode(const std::string& message_code);
  int GetUnreadCount(const std::string& recipient);

  // Audit operations - get pending items for domain creators
  std::vector<DomainInstance> GetPendingInstances(const std::string& creator_username);
  std::vector<Audit> GetPendingApplyAuditsForCreator(const std::string& creator_username,
                                                     int apply_type = -1);

  // Debug utilities
  bool GetTableData(const std::string& table, std::vector<std::string>& columns,
                    std::vector<std::vector<std::string>>& rows);
  bool ListTables(std::vector<std::string>& tables);

 private:
  Database();
  ~Database();
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;
  class Impl;
  std::unique_ptr<Impl> impl_;
  bool is_open_;
  bool OpenAtPath(const std::string& db_path, const std::string& db_dir,
                  const std::string& info_path);
  bool ReplaceVisibleUsers(const std::string& domain_code,
                           const std::vector<VisibleUser>& visible_users, bool allow_partial);
};

#endif  // DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_H_
