#ifndef DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_H_
#define DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <sqlite3.h>

struct User {
  int id;
  std::string username;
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

struct ExportFileItem {
  std::string file_code;
  std::string file_name;
  std::string file_path;
  std::string file_hash;
  std::string approve_sig;
  long long file_size = 0;
};

struct ExportAudit {
  long long id = 0;
  std::string apply_code;
  int apply_type = 0;
  std::string instance_code;
  std::string public_key;
  std::string applicant;
  int file_count;
  long long total_file_size;
  std::string status;
  std::string apply_time;
  std::string reason;
  std::vector<ExportFileItem> file_items;
};

struct DomainInstance {
  long long id = 0;
  std::string instance_code;
  std::string domain_public_key;
  std::string status;
  std::string name;
  std::string creator;
  std::string disk_partition;
  std::string created_at;
  std::string duration;
  std::string volume_id;
  long long volume_size;
  std::string auth_file;
  std::string acl;
  std::string extra;
  std::vector<ExportAudit> export_audits;
  std::vector<std::string> whitelist;
};

struct VisibleUser {
  long long id = 0;
  std::string public_key;
  std::string account;
  std::string auth_user_id;
  std::string auth_user_name;
};

struct Domain {
  long long id = 0;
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
  std::vector<DomainInstance> domain_instances;
  std::vector<ExportAudit> export_audits;
};

struct Message {
  long long id = 0;
  std::string recipient;
  std::string message_code;
  std::string content;
  bool read = false;
  std::string created_at;
  std::string extra_info;
};

struct SyncOutboxEntry {
  std::string mutation_id;
  std::string account;
  std::string device_id;
  std::string entity_type;
  std::string entity_id;
  std::string op;
  std::string payload;
  int64_t base_version;
  std::string created_at;
  std::string status;
};

struct SyncObjectVersion {
  std::string entity_type;
  std::string entity_id;
  int64_t version;
  std::string updated_at;
};

class Database {
 public:
  static Database& GetInstance();

  bool Open();
  void Close();
  bool IsOpen() const;

  // Initialize database tables
  bool InitTables();

  // User operations
  bool RegisterUser(const std::string& username, const std::string& password);
  std::unique_ptr<User> LoginUser(const std::string& username, const std::string& password);
  std::unique_ptr<User> GetUserByUsername(const std::string& username);
  bool UserExists(const std::string& username);
  bool UpdateUserTokens(int user_id, const std::string& token, const std::string& refresh_token);
  bool UpdateUserInfo(int user_id, const User& user);

  // Session management
  bool SaveSession(const std::string& username);
  std::string LoadSession();
  bool ClearSession();

  // Domain operations
  bool AddDomain(const Domain& domain);
  bool UpdateDomain(const std::string& identifier, const Domain& domain);
  bool RemoveDomain(const std::string& identifier);
  std::vector<Domain> GetDomains(const std::string& status_filter = "");
  std::unique_ptr<Domain> FindDomainByIdentifier(const std::string& identifier);
  std::unique_ptr<Domain> GetDomain(const std::string& identifier);
  bool UpdateDomainStatus(const std::string& identifier, const std::string& status);
  bool UpdateDomainStatusAndDescription(const std::string& identifier, const std::string& status,
                                        const std::string& description);

  // Instance operations
  bool SaveDomainInstance(DomainInstance& detail);
  bool UpdateDomainInstanceAuthFileAndAcl(const std::string& identifier,
                                          const std::string& auth_file, const std::string& acl);
  std::unique_ptr<DomainInstance> GetDomainInstance(const std::string& identifier);
  std::vector<DomainInstance> GetDomainInstances(const std::string& domain_public_key = "",
                                                 const std::string& status_filter = "");
  bool IsVolumeIdUsed(const std::string& volume_id, bool* query_ok = nullptr);
  std::string GetInstanceIdByVolumeId(const std::string& volume_id);
  std::string GetDiskPartitionByVolumeId(const std::string& volume_id);
  bool UpdateInstanceStatus(const std::string& instance_id, const std::string& status);
  bool DeleteInstance(const std::string& identifier);

  // Export audit operations
  bool CreateExportAudit(ExportAudit& audit);
  std::unique_ptr<ExportAudit> GetExportAudit(const std::string& audit_id);
  std::unique_ptr<ExportAudit> GetExportAuditByApplyCode(const std::string& apply_code);
  std::vector<ExportAudit> GetExportAudits(const std::string& instance_code = "",
                                           int apply_type = -1);
  bool UpdateExportAuditStatus(const std::string& audit_id, const std::string& status);
  bool UpdateExportAuditApplyInfo(const std::string& audit_id, const std::string& apply_code,
                                  int apply_type);
  bool UpdateExportAuditFileItems(const std::string& audit_id,
                                  const std::vector<ExportFileItem>& items);
  std::vector<ExportAudit> GetPendingExportAudits(const std::string& domain_public_key = "");

  // Message operations
  bool AddMessage(const Message& message);
  std::vector<Message> GetMessages(const std::string& recipient, const std::string& filter = "all");
  std::unique_ptr<Message> GetMessage(const std::string& message_id);
  std::unique_ptr<Message> GetMessageByCode(const std::string& recipient,
                                            const std::string& message_code);
  bool MarkMessageAsRead(const std::string& message_id);
  int MarkAllMessagesAsRead(const std::string& recipient);
  bool DeleteMessage(const std::string& message_id);
  int GetUnreadCount(const std::string& recipient);

  // Audit operations - get pending items for domain creators
  std::vector<DomainInstance> GetPendingInstances(const std::string& creator_username);
  std::vector<ExportAudit> GetPendingApplyAuditsForCreator(const std::string& creator_username,
                                                           int apply_type = -1);

  // Sync state operations
  std::string GetSyncState(const std::string& key);
  bool SetSyncState(const std::string& key, const std::string& value);
  std::string GetDeviceId();
  int64_t GetLastSyncSeq(const std::string& account);
  bool SetLastSyncSeq(const std::string& account, int64_t seq);

  // Object version operations
  int64_t GetObjectVersion(const std::string& entity_type, const std::string& entity_id);
  bool SetObjectVersion(const std::string& entity_type, const std::string& entity_id,
                        int64_t version);

  // Outbox operations
  std::string EnqueueMutation(const std::string& account, const std::string& entity_type,
                              const std::string& entity_id, const std::string& op,
                              const std::string& payload);
  std::vector<SyncOutboxEntry> GetPendingMutations(const std::string& account, int limit = 50);
  bool RemoveMutation(const std::string& mutation_id);
  bool MarkMutationFailed(const std::string& mutation_id);

  // Debug utilities
  bool GetTableData(const std::string& table, std::vector<std::string>& columns,
                    std::vector<std::vector<std::string>>& rows);
  bool ListTables(std::vector<std::string>& tables);

 private:
  Database();
  ~Database();
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  sqlite3* db_;
  bool is_open_;

  bool ExecuteSql(const std::string& sql);
  std::string EscapeString(const std::string& str);
};

#endif  // DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_H_
