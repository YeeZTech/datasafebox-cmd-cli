#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <unistd.h>

#include "db/database.h"
#include "db/database_path.h"
#include "utils/utils.h"

namespace fs = std::filesystem;

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

constexpr const char* kDbFile = "ac4b375ce02b9fa17cceb5ecd7c082f6.sqlite";
constexpr const char* kUserAId = "auth-user-1";
constexpr const char* kUserAHash = "6ece4a861a73c1ecccf5eee1c2022add";
constexpr const char* kUserBId = "auth-user-2";
constexpr const char* kUserBHash = "7bda4b2f0ae5b3da2f41f750626cb17d";

std::string MakeTimestamp() { return utils::GetCurrentTimestamp(); }

std::string JoinPath(const std::string& base, const std::string& suffix) { return base + suffix; }

std::string AnonymousDatabasePath(const std::string& home) {
  return JoinPath(
      home, "/.local/share/yeeztech/datasafebox-client/anonymous/QML/OfflineStorage/Databases/" +
                std::string(kDbFile));
}

std::string UserDatabasePath(const std::string& home, const std::string& user_hash) {
  return JoinPath(home, "/.local/share/yeeztech/datasafebox-client/users/" + user_hash +
                            "/QML/OfflineStorage/Databases/" + std::string(kDbFile));
}

struct SmokeFixture {
  SmokeFixture() {
    char temp_dir_template[] = "/tmp/dv-database-smoke.XXXXXX";
    char* created = mkdtemp(temp_dir_template);
    if (!created) {
      return;
    }
    temp_dir = created;
    home = temp_dir;
    home_ready = (setenv("HOME", temp_dir.c_str(), 1) == 0);
  }

  ~SmokeFixture() {
    Database::GetInstance().Close();
    if (!temp_dir.empty()) {
      fs::remove_all(temp_dir);
    }
  }

  std::string temp_dir;
  std::string home;
  bool home_ready = false;
};

User MakeUser(const std::string& auth_user_id, const std::string& username,
              const std::string& auth_user_name, const std::string& email, const std::string& phone,
              const std::string& avatar, const std::string& password) {
  User user;
  user.username = username;
  user.password = password;
  user.auth_user_id = auth_user_id;
  user.auth_user_name = auth_user_name;
  user.phone = phone;
  user.email = email;
  user.avatar = avatar;
  user.last_login_time = MakeTimestamp();
  user.is_set_password = true;
  return user;
}

Domain MakeDomain(const User& creator) {
  Domain domain;
  domain.domain_code = "domain-1";
  domain.name = "DomainOne";
  domain.creator = creator.auth_user_id;
  domain.status = "运行中";
  domain.payer = "创建者";
  domain.description = "initial description";
  domain.public_key = "pub-key-1";
  domain.private_key = "pri-key-1";
  domain.created_at = MakeTimestamp();
  domain.updated_at = MakeTimestamp();
  domain.visible_users = {{"", creator.auth_user_id}, {"", "viewer-1"}};
  return domain;
}

DomainInstance MakeInstance(const Domain& domain, const User& creator) {
  DomainInstance instance;
  instance.instance_code = "inst-1";
  instance.domain_code = domain.domain_code;
  instance.status = "待审核";
  instance.name = "InstanceOne";
  instance.creator = creator.auth_user_id;
  instance.disk_partition = "/dev/sdb1";
  instance.created_at = MakeTimestamp();
  instance.volume_id = "vol-1";
  instance.volume_size = 1024;
  instance.auth_file = "auth-file";
  instance.acl = "[{\"file_path\":\"/bin/ls\"}]";
  instance.extra = "{\"from\":\"smoke\"}";
  return instance;
}

FileItem MakeFileItem() {
  FileItem file_item;
  file_item.file_code = "file-1";
  file_item.file_name = "report.txt";
  file_item.file_path = "/tmp/report.txt";
  file_item.file_hash = "hash-1";
  file_item.status = "pending";
  file_item.file_size = 123;
  return file_item;
}

Audit MakeAudit(const DomainInstance& instance) {
  Audit audit;
  audit.apply_code = "audit-1";
  audit.apply_type = 2;
  audit.instance_code = instance.instance_code;
  audit.file_count = 1;
  audit.total_file_size = 123;
  audit.status = "待审核";
  audit.apply_time = MakeTimestamp();
  audit.reason = "need export";
  audit.file_items.push_back(MakeFileItem());
  return audit;
}

Message MakeMessage(const std::string& recipient, const std::string& message_code,
                    const std::string& content) {
  Message message;
  message.recipient = recipient;
  message.message_code = message_code;
  message.content = content;
  message.read = false;
  message.created_at = MakeTimestamp();
  message.extra_info = "{\"kind\":\"notice\"}";
  return message;
}

}  // namespace

int main() {
  SmokeFixture fixture;
  CHECK_OR_FAIL(!fixture.temp_dir.empty(), "failed to create temporary HOME");
  CHECK_OR_FAIL(fixture.home_ready, "failed to set HOME");

  const std::string anonymous_db_path = AnonymousDatabasePath(fixture.home);
  const std::string user_a_db_path = UserDatabasePath(fixture.home, kUserAHash);
  const std::string user_b_db_path = UserDatabasePath(fixture.home, kUserBHash);

  Database& db = Database::GetInstance();

  CHECK_OR_FAIL(db.LoadSession().empty(), "session should start empty");
  CHECK_OR_FAIL(database_path::GetDatabasePath() == anonymous_db_path,
                "anonymous database path mismatch");
  CHECK_OR_FAIL(database_path::GetDatabasePathForAuthUserId(kUserAId) == user_a_db_path,
                "user A database path mismatch");
  CHECK_OR_FAIL(database_path::GetDatabasePathForAuthUserId(kUserBId) == user_b_db_path,
                "user B database path mismatch");
  CHECK_OR_FAIL(user_a_db_path != user_b_db_path, "user database paths should differ");

  CHECK_OR_FAIL(db.Open(), "failed to open anonymous database");

  std::vector<std::string> tables;
  CHECK_OR_FAIL(db.ListTables(tables), "failed to list tables");
  const std::vector<std::string> expected_tables = {"audit",   "domain", "instance",
                                                    "message", "user",   "visible_user"};
  CHECK_OR_FAIL(tables == expected_tables, "unexpected table list");

  std::vector<std::string> columns;
  std::vector<std::vector<std::string>> rows;
  CHECK_OR_FAIL(db.GetTableData("user", columns, rows), "failed to read anonymous user table");
  CHECK_OR_FAIL(rows.empty(), "anonymous user table should be empty");

  db.Close();

  CHECK_OR_FAIL(db.OpenForAuthUserId(kUserAId), "failed to open user A database");
  CHECK_OR_FAIL(db.IsOpen(), "database should be open for user A");

  User user = MakeUser(kUserAId, "alice", "Alice", "alice@example.com", "13800000000",
                       "avatar://alice", "pw");
  CHECK_OR_FAIL(db.UpsertUserByAuthUserId(user), "failed to upsert user A");
  CHECK_OR_FAIL(db.UserExists("alice"), "user A should exist");
  CHECK_OR_FAIL(db.UpdateUserTokensByAuthUserId(user.auth_user_id, "token-1", "refresh-1"),
                "failed to update user A tokens");

  User updated_user;
  updated_user.auth_user_name = "Alice Zhang";
  updated_user.email = "alice.zhang@example.com";
  CHECK_OR_FAIL(db.UpdateUserInfo("alice", updated_user), "failed to update user A info");

  auto loaded_user = db.GetUserByAuthUserId(user.auth_user_id);
  CHECK_OR_FAIL(loaded_user != nullptr, "failed to load user A");
  CHECK_OR_FAIL(loaded_user->auth_user_name == "Alice Zhang", "user A name mismatch");
  CHECK_OR_FAIL(loaded_user->email == "alice.zhang@example.com", "user A email mismatch");

  CHECK_OR_FAIL(db.SaveSession(user.auth_user_id), "failed to save session");
  CHECK_OR_FAIL(db.LoadSession() == user.auth_user_id, "failed to load session");
  CHECK_OR_FAIL(database_path::GetDatabasePath() == user_a_db_path,
                "current database path should point to user A");

  db.Close();
  CHECK_OR_FAIL(db.Open(), "failed to reopen current session database");

  Domain domain = MakeDomain(user);
  CHECK_OR_FAIL(db.AddDomain(domain), "failed to add domain");
  CHECK_OR_FAIL(db.DomainNameExists(domain.name), "domain should exist");

  auto loaded_domain = db.GetDomain("pub-key-1");
  CHECK_OR_FAIL(loaded_domain != nullptr, "failed to load domain by public key");
  CHECK_OR_FAIL(loaded_domain->visible_users.size() == 2, "unexpected visible user count");

  DomainInstance instance = MakeInstance(domain, user);
  CHECK_OR_FAIL(db.SaveDomainInstance(instance), "failed to save instance");

  bool query_ok = false;
  CHECK_OR_FAIL(db.IsVolumeIdUsed("vol-1", &query_ok), "volume should be used");
  CHECK_OR_FAIL(query_ok, "volume query should succeed");
  CHECK_OR_FAIL(db.GetInstanceCodeByVolumeId("vol-1") == "inst-1", "instance code mismatch");
  CHECK_OR_FAIL(db.GetDiskPartitionByVolumeId("vol-1") == "/dev/sdb1", "disk partition mismatch");
  CHECK_OR_FAIL(db.GetPendingInstances(user.auth_user_id).size() == 1,
                "pending instance query mismatch");

  Audit audit = MakeAudit(instance);
  FileItem file_item = audit.file_items.front();
  CHECK_OR_FAIL(db.CreateAudit(audit), "failed to create audit");
  CHECK_OR_FAIL(audit.domain_code == domain.domain_code, "audit domain should be auto-filled");
  CHECK_OR_FAIL(audit.applicant == instance.creator, "audit applicant should be auto-filled");
  CHECK_OR_FAIL(db.GetPendingAudits(domain.domain_code).size() == 1, "pending audit mismatch");
  CHECK_OR_FAIL(db.GetPendingApplyAuditsForCreator(user.auth_user_id, 2).size() == 1,
                "pending creator audit mismatch");

  Message message1 = MakeMessage(user.auth_user_id, "msg-1", "hello");
  CHECK_OR_FAIL(db.AddMessage(message1), "failed to add message1");
  CHECK_OR_FAIL(db.GetUnreadCount(user.auth_user_id) == 1, "unread count mismatch");
  CHECK_OR_FAIL(db.GetMessages(user.auth_user_id, "unread").size() == 1,
                "unread message query mismatch");
  CHECK_OR_FAIL(db.MarkMessageAsReadByCode("msg-1"), "failed to mark message as read");
  CHECK_OR_FAIL(db.GetUnreadCount(user.auth_user_id) == 0, "unread count should be zero");

  Message message2 = MakeMessage(user.auth_user_id, "msg-2", "second");
  CHECK_OR_FAIL(db.AddMessage(message2), "failed to add message2");
  CHECK_OR_FAIL(db.MarkAllMessagesAsRead(user.auth_user_id) == 1,
                "mark-all should return unread count");
  CHECK_OR_FAIL(db.DeleteMessageByCode("msg-1"), "failed to delete message1");
  CHECK_OR_FAIL(db.GetMessageByCode("msg-1") == nullptr, "message1 should be deleted");

  CHECK_OR_FAIL(db.UpdateDomainInstanceAuthFileAndAclByCode(instance.instance_code, "auth-v2",
                                                            "[{\"file_path\":\"/bin/cat\"}]"),
                "failed to update instance auth file");
  CHECK_OR_FAIL(db.UpdateInstanceStatusByCode(instance.instance_code, "运行中"),
                "failed to update instance status");

  auto loaded_instance = db.GetDomainInstance("inst-1");
  CHECK_OR_FAIL(loaded_instance != nullptr, "failed to load instance");
  CHECK_OR_FAIL(loaded_instance->status == "运行中", "instance status mismatch");
  CHECK_OR_FAIL(loaded_instance->auth_file == "auth-v2", "instance auth file mismatch");

  CHECK_OR_FAIL(db.UpdateAuditFileItemsByApplyCode("audit-1", {file_item}),
                "failed to update audit files");
  CHECK_OR_FAIL(db.UpdateAuditStatusByApplyCode("audit-1", "已授权"),
                "failed to update audit status");
  auto loaded_audit = db.GetAuditByApplyCode("audit-1");
  CHECK_OR_FAIL(loaded_audit != nullptr, "failed to load audit");
  CHECK_OR_FAIL(loaded_audit->status == "已授权", "audit status mismatch");

  Domain cached_domain = domain;
  cached_domain.description = "cache updated";
  cached_domain.updated_at = MakeTimestamp();
  cached_domain.visible_users = {{"", "viewer-2"}};
  CHECK_OR_FAIL(db.UpsertDomainCache(cached_domain), "failed to upsert domain cache");
  loaded_domain = db.GetDomain("domain-1");
  CHECK_OR_FAIL(loaded_domain != nullptr, "failed to reload domain");
  CHECK_OR_FAIL(loaded_domain->visible_users.size() == 1, "visible users should be replaced");
  CHECK_OR_FAIL(loaded_domain->visible_users[0].auth_user_id == "viewer-2",
                "visible user replacement mismatch");

  Domain renamed_domain = *loaded_domain;
  renamed_domain.domain_code = "domain-2";
  renamed_domain.name = "DomainTwo";
  renamed_domain.description = "renamed";
  renamed_domain.updated_at = MakeTimestamp();
  renamed_domain.visible_users = {{"", user.auth_user_id}};
  CHECK_OR_FAIL(db.UpdateDomain("domain-1", renamed_domain), "failed to rename domain");
  CHECK_OR_FAIL(db.UpdateDomainStatus("domain-2", "已关闭"), "failed to update domain status");
  CHECK_OR_FAIL(db.UpdateDomainStatusAndDescription("domain-2", "运行中", "reopened"),
                "failed to update domain description");

  loaded_domain = db.GetDomain("domain-2");
  CHECK_OR_FAIL(loaded_domain != nullptr, "failed to load renamed domain");
  CHECK_OR_FAIL(loaded_domain->name == "DomainTwo", "renamed domain name mismatch");
  CHECK_OR_FAIL(loaded_domain->description == "reopened", "renamed domain description mismatch");

  loaded_instance = db.GetDomainInstance("inst-1");
  CHECK_OR_FAIL(loaded_instance != nullptr, "failed to reload instance");
  CHECK_OR_FAIL(loaded_instance->domain_code == "domain-2", "instance domain code mismatch");

  loaded_audit = db.GetAuditByApplyCode("audit-1");
  CHECK_OR_FAIL(loaded_audit != nullptr, "failed to reload audit");
  CHECK_OR_FAIL(loaded_audit->domain_code == "domain-2", "audit domain code mismatch");

  DomainInstance second_instance = instance;
  second_instance.instance_code = "inst-2";
  second_instance.name = "InstanceTwo";
  second_instance.volume_id = "vol-2";
  second_instance.domain_code = "domain-2";
  second_instance.status = "待审核";
  CHECK_OR_FAIL(db.SaveDomainInstance(second_instance), "failed to save second instance");

  Audit second_audit = audit;
  second_audit.apply_code = "audit-2";
  second_audit.instance_code = second_instance.instance_code;
  second_audit.domain_code = "domain-2";
  second_audit.applicant = user.auth_user_id;
  second_audit.status = "待审核";
  second_audit.apply_time = MakeTimestamp();
  CHECK_OR_FAIL(db.CreateAudit(second_audit), "failed to create second audit");
  CHECK_OR_FAIL(db.DeleteInstanceByCode("inst-2"), "failed to delete second instance");
  CHECK_OR_FAIL(db.GetDomainInstance("inst-2") == nullptr, "second instance should be deleted");
  CHECK_OR_FAIL(db.GetAuditByApplyCode("audit-2") == nullptr, "second audit should be deleted");

  Domain minimal_cached_domain;
  minimal_cached_domain.domain_code = "domain-cache";
  minimal_cached_domain.creator = user.auth_user_id;
  minimal_cached_domain.updated_at = MakeTimestamp();
  CHECK_OR_FAIL(db.UpsertDomainCache(minimal_cached_domain),
                "failed to upsert minimal cached domain");

  DomainInstance hydrated_instance;
  hydrated_instance.instance_code = "inst-cache";
  hydrated_instance.domain_code = minimal_cached_domain.domain_code;
  hydrated_instance.status = "待审核";
  hydrated_instance.name = "InstanceCache";
  hydrated_instance.creator = user.auth_user_id;
  hydrated_instance.created_at = MakeTimestamp();
  CHECK_OR_FAIL(db.SaveDomainInstance(hydrated_instance),
                "failed to save hydrated instance for cached domain");

  Audit cached_audit;
  cached_audit.apply_code = "audit-cache";
  cached_audit.apply_type = 1;
  cached_audit.instance_code = hydrated_instance.instance_code;
  cached_audit.domain_code = minimal_cached_domain.domain_code;
  cached_audit.applicant = user.auth_user_id;
  cached_audit.file_count = 1;
  cached_audit.total_file_size = 123;
  cached_audit.status = "待审核";
  cached_audit.apply_time = MakeTimestamp();
  cached_audit.file_items.push_back(MakeFileItem());
  CHECK_OR_FAIL(db.CreateAudit(cached_audit), "failed to create cached audit");

  bool found_cached_instance = false;
  for (const auto& pending_instance : db.GetPendingInstances(user.auth_user_id)) {
    if (pending_instance.instance_code == "inst-cache") {
      found_cached_instance = true;
      break;
    }
  }
  CHECK_OR_FAIL(found_cached_instance,
                "pending instance query should work with minimal cached domain");

  bool found_cached_audit = false;
  for (const auto& pending_audit : db.GetPendingApplyAuditsForCreator(user.auth_user_id, 1)) {
    if (pending_audit.apply_code == "audit-cache") {
      CHECK_OR_FAIL(pending_audit.domain_code == minimal_cached_domain.domain_code,
                    "pending creator audit should retain domain code for join query");
      found_cached_audit = true;
      break;
    }
  }
  CHECK_OR_FAIL(found_cached_audit,
                "pending creator audit query should work with minimal cached domain");
  CHECK_OR_FAIL(db.RemoveDomain("domain-cache"), "failed to remove cached domain fixture");

  CHECK_OR_FAIL(db.GetTableData("domain", columns, rows), "failed to read domain table");
  CHECK_OR_FAIL(!rows.empty(), "domain table should not be empty");

  CHECK_OR_FAIL(db.OpenForAuthUserId(kUserBId), "failed to switch to user B database");
  CHECK_OR_FAIL(db.GetTableData("user", columns, rows), "failed to read user B table");
  CHECK_OR_FAIL(rows.empty(), "user B table should start empty");
  CHECK_OR_FAIL(db.GetDomain("domain-2") == nullptr, "user B should not see user A domain");
  CHECK_OR_FAIL(db.GetMessages(kUserAId, "all").empty(), "user B should not see user A messages");

  User user_b = MakeUser(kUserBId, "bob", "Bob", "", "", "", "pw-b");
  CHECK_OR_FAIL(db.UpsertUserByAuthUserId(user_b), "failed to upsert user B");
  CHECK_OR_FAIL(db.SaveSession(user_b.auth_user_id), "failed to save user B session");
  CHECK_OR_FAIL(database_path::GetDatabasePath() == user_b_db_path,
                "current database path should point to user B");

  CHECK_OR_FAIL(db.OpenForAuthUserId(kUserAId), "failed to switch back to user A database");
  CHECK_OR_FAIL(db.GetUserByAuthUserId(kUserBId) == nullptr,
                "user A database should not contain user B");
  loaded_domain = db.GetDomain("domain-2");
  CHECK_OR_FAIL(loaded_domain != nullptr, "failed to restore user A domain after switch");

  CHECK_OR_FAIL(db.RemoveDomain("domain-2"), "failed to remove domain");
  CHECK_OR_FAIL(db.GetDomain("domain-2") == nullptr, "domain should be deleted");

  CHECK_OR_FAIL(db.ClearSession(), "failed to clear session");
  CHECK_OR_FAIL(database_path::GetDatabasePath() == anonymous_db_path,
                "database path should return to anonymous");
  CHECK_OR_FAIL(db.Open(), "failed to reopen anonymous database");
  CHECK_OR_FAIL(db.GetTableData("user", columns, rows), "failed to read anonymous user table");
  CHECK_OR_FAIL(rows.empty(), "anonymous user table should remain empty");

  return 0;
}
