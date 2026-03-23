#include "database.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include "database_path.h"
#include "utils/json_helper.h"
#include "utils/utils.h"

namespace {
bool IsNullLiteral(const std::string& value) { return value == "null"; }

std::string NormalizeNullableText(const std::string& value) {
  return IsNullLiteral(value) ? "" : value;
}

std::string ColumnText(sqlite3_stmt* stmt, int index) {
  const char* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, index));
  return text ? text : "";
}

User ReadUser(sqlite3_stmt* stmt) {
  User user;
  user.username = ColumnText(stmt, 0);
  user.password = ColumnText(stmt, 1);
  user.created_at = ColumnText(stmt, 2);
  user.token = ColumnText(stmt, 3);
  user.refresh_token = ColumnText(stmt, 4);
  user.auth_user_id = ColumnText(stmt, 5);
  user.auth_user_name = ColumnText(stmt, 6);
  user.phone = ColumnText(stmt, 7);
  user.email = ColumnText(stmt, 8);
  user.avatar = ColumnText(stmt, 9);
  user.last_login_time = ColumnText(stmt, 10);
  user.is_set_password = sqlite3_column_int(stmt, 11) == 1;
  return user;
}

VisibleUser ReadVisibleUser(sqlite3_stmt* stmt) {
  VisibleUser user;
  user.domain_code = ColumnText(stmt, 0);
  user.auth_user_id = ColumnText(stmt, 1);
  return user;
}

Domain ReadDomain(sqlite3_stmt* stmt) {
  Domain domain;
  domain.domain_code = ColumnText(stmt, 0);
  domain.name = ColumnText(stmt, 1);
  domain.creator = ColumnText(stmt, 2);
  domain.status = ColumnText(stmt, 3);
  domain.payer = ColumnText(stmt, 4);
  domain.description = ColumnText(stmt, 5);
  domain.public_key = ColumnText(stmt, 6);
  domain.private_key = ColumnText(stmt, 7);
  domain.created_at = ColumnText(stmt, 8);
  domain.updated_at = ColumnText(stmt, 9);
  return domain;
}

void PopulateWhitelist(DomainInstance& instance) {
  instance.whitelist.clear();
  if (instance.acl.empty()) {
    return;
  }

  auto items = json_helper::ParseJsonArray(instance.acl);
  for (const auto& item : items) {
    auto it = item.find("file_path");
    if (it != item.end() && !it->second.empty()) {
      instance.whitelist.push_back(it->second);
    }
  }
}

DomainInstance ReadDomainInstance(sqlite3_stmt* stmt) {
  DomainInstance instance;
  instance.instance_code = ColumnText(stmt, 0);
  instance.domain_code = ColumnText(stmt, 1);
  instance.status = ColumnText(stmt, 2);
  instance.name = ColumnText(stmt, 3);
  instance.creator = ColumnText(stmt, 4);
  instance.disk_partition = ColumnText(stmt, 5);
  instance.created_at = ColumnText(stmt, 6);
  instance.volume_id = ColumnText(stmt, 7);
  instance.volume_size = sqlite3_column_int64(stmt, 8);
  instance.auth_file = ColumnText(stmt, 9);
  instance.acl = ColumnText(stmt, 10);
  instance.extra = ColumnText(stmt, 11);
  PopulateWhitelist(instance);
  return instance;
}

Audit ReadAudit(sqlite3_stmt* stmt) {
  Audit audit;
  audit.apply_code = ColumnText(stmt, 0);
  audit.apply_type = sqlite3_column_int(stmt, 1);
  audit.instance_code = ColumnText(stmt, 2);
  audit.domain_code = ColumnText(stmt, 3);
  audit.applicant = ColumnText(stmt, 4);
  audit.file_count = sqlite3_column_int(stmt, 5);
  audit.total_file_size = sqlite3_column_int64(stmt, 6);
  audit.status = ColumnText(stmt, 7);
  audit.apply_time = ColumnText(stmt, 8);
  audit.reason = ColumnText(stmt, 9);
  std::string file_paths = ColumnText(stmt, 10);
  if (!file_paths.empty()) {
    audit.file_items = json_helper::JsonArrayToFileItems(file_paths);
  }
  return audit;
}

Message ReadMessage(sqlite3_stmt* stmt) {
  Message msg;
  msg.recipient = ColumnText(stmt, 0);
  msg.message_code = ColumnText(stmt, 1);
  msg.content = ColumnText(stmt, 2);
  msg.read = sqlite3_column_int(stmt, 3) == 1;
  msg.created_at = ColumnText(stmt, 4);
  msg.extra_info = ColumnText(stmt, 5);
  return msg;
}
}  // namespace

Database& Database::GetInstance() {
  static Database instance;
  return instance;
}

Database::Database() : db_(nullptr), is_open_(false) {}

Database::~Database() { Close(); }

bool Database::Open() {
  if (is_open_) return true;

  std::string db_path = database_path::GetDatabasePath();
  std::string db_dir = database_path::GetDatabaseDir();

  if (!database_path::EnsureDirectoryExists(db_dir)) {
    return false;
  }

  // Ensure Qt LocalStorage metadata file exists to keep compatibility with Qt
  // client
  {
    std::string info_path = database_path::GetDatabaseInfoPath();
    std::ifstream info_file(info_path);
    if (!info_file.is_open()) {
      std::ofstream out(info_path);
      if (out.is_open()) {
        out << "[General]\n";
        out << "Name=SecurityDomainsDB\n";
        out << "Version=1.0\n";
        out << "Description=Security Domains Data Storage\n";
        out << "EstimatedSize=5242880\n";
        out << "Driver=QSQLITE\n";
        out.close();
      }
    }
  }

  int rc = sqlite3_open(db_path.c_str(), &db_);
  if (rc != SQLITE_OK) {
    if (db_) {
      sqlite3_close(db_);
      db_ = nullptr;
    }
    return false;
  }

  sqlite3_busy_timeout(db_, 5000);

  is_open_ = true;
  return InitTables();
}

void Database::Close() {
  if (db_) {
    sqlite3_close(db_);
    db_ = nullptr;
  }
  is_open_ = false;
}

bool Database::IsOpen() const { return is_open_; }

bool Database::ExecuteSql(const std::string& sql) {
  if (!is_open_ || !db_) return false;

  char* err_msg = nullptr;
  int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err_msg);

  if (rc != SQLITE_OK) {
    if (err_msg) {
      sqlite3_free(err_msg);
    }
    return false;
  }
  return true;
}

std::string Database::EscapeString(const std::string& str) {
  std::string result;
  for (char c : str) {
    if (c == '\'')
      result += "''";
    else
      result += c;
  }
  return result;
}

bool Database::InitTables() {
  const char* schema_sql = R"(
        BEGIN IMMEDIATE;
        CREATE TABLE IF NOT EXISTS domain(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            domain_code TEXT NOT NULL UNIQUE,
            name TEXT NOT NULL,
            creator TEXT NOT NULL,
            status TEXT NOT NULL,
            payer TEXT NOT NULL,
            description TEXT,
            public_key TEXT NOT NULL UNIQUE,
            private_key TEXT,
            created_at TEXT NOT NULL,
            updated_at TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS visible_user(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            domain_code TEXT NOT NULL,
            auth_user_id TEXT NOT NULL,
            UNIQUE(domain_code, auth_user_id)
        );

        CREATE TABLE IF NOT EXISTS "instance"(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            instance_code TEXT NOT NULL UNIQUE,
            domain_code TEXT NOT NULL,
            status TEXT NOT NULL,
            name TEXT NOT NULL,
            creator TEXT NOT NULL,
            disk_partition TEXT,
            created_at TEXT,
            volumn_id TEXT,
            volumn_size INTEGER,
            auth_file TEXT,
            acl TEXT,
            extra TEXT
        );

        CREATE TABLE IF NOT EXISTS "user"(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT,
            password TEXT,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP,
            token TEXT,
            refresh_token TEXT,
            auth_user_id TEXT NOT NULL UNIQUE,
            auth_user_name TEXT,
            phone TEXT,
            email TEXT,
            avatar TEXT,
            last_login_time TEXT,
            is_set_password INTEGER DEFAULT 0,
            updated_at TEXT
        );

        CREATE TABLE IF NOT EXISTS audit(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            apply_code TEXT NOT NULL UNIQUE,
            apply_type INTEGER NOT NULL,
            instance_code TEXT NOT NULL,
            domain_code TEXT NOT NULL,
            applicant TEXT NOT NULL,
            file_count INTEGER NOT NULL,
            total_file_size INTEGER NOT NULL,
            status TEXT NOT NULL,
            apply_time TEXT NOT NULL,
            reason TEXT,
            file_paths TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS message(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            recipient TEXT NOT NULL,
            message_code TEXT NOT NULL UNIQUE,
            content TEXT NOT NULL,
            read INTEGER NOT NULL DEFAULT 0,
            created_at TEXT NOT NULL,
            extra_info TEXT
        );
        COMMIT;
    )";

  if (!ExecuteSql(schema_sql)) {
    ExecuteSql("ROLLBACK");
    return false;
  }

  return true;
}

// User operations
bool Database::RegisterUser(const std::string& username, const std::string& password) {
  if (!is_open_ || username.empty()) return false;

  User user;
  user.username = username;
  user.password = password;
  user.auth_user_id = username;
  user.auth_user_name = username;
  return UpsertUserByAuthUserId(user);
}

std::unique_ptr<User> Database::LoginUser(const std::string& username,
                                          const std::string& password) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT username, password, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password "
      "FROM \"user\" WHERE username = '" +
      EscapeString(username) + "' AND password = '" + EscapeString(password) + "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<User> user;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    user = std::make_unique<User>(ReadUser(stmt));
  }

  sqlite3_finalize(stmt);
  return user;
}

std::unique_ptr<User> Database::GetUserByUsername(const std::string& username) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT username, password, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password "
      "FROM \"user\" WHERE username = '" +
      EscapeString(username) +
      "' ORDER BY COALESCE(updated_at, created_at) DESC, created_at DESC, username DESC LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<User> user;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    user = std::make_unique<User>(ReadUser(stmt));
  }

  sqlite3_finalize(stmt);
  return user;
}

std::unique_ptr<User> Database::GetUserByAuthUserId(const std::string& auth_user_id) {
  if (!is_open_ || auth_user_id.empty()) return nullptr;

  std::string sql =
      "SELECT username, password, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password "
      "FROM \"user\" WHERE auth_user_id = '" +
      EscapeString(auth_user_id) +
      "' ORDER BY COALESCE(updated_at, created_at) DESC, created_at DESC, auth_user_id DESC "
      "LIMIT 1";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<User> user;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    user = std::make_unique<User>(ReadUser(stmt));
  }

  sqlite3_finalize(stmt);
  return user;
}

std::vector<User> Database::FindUsersByName(const std::string& name) {
  std::vector<User> users;
  if (!is_open_ || name.empty()) return users;

  std::string sql =
      "SELECT username, password, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password "
      "FROM \"user\" WHERE LOWER(COALESCE(auth_user_name, '')) = LOWER('" +
      EscapeString(name) + "') OR LOWER(COALESCE(username, '')) = LOWER('" + EscapeString(name) +
      "') ORDER BY COALESCE(updated_at, created_at) DESC, created_at DESC, auth_user_id DESC";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return users;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    users.push_back(ReadUser(stmt));
  }

  sqlite3_finalize(stmt);
  return users;
}

bool Database::UserExists(const std::string& username) {
  if (!is_open_) return false;

  std::string sql = "SELECT 1 FROM \"user\" WHERE LOWER(username) = LOWER('" +
                    EscapeString(username) + "') LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
  sqlite3_finalize(stmt);
  return exists;
}

bool Database::DomainNameExists(const std::string& name) {
  if (!is_open_ || name.empty()) return false;

  std::string sql = "SELECT 1 FROM domain WHERE name = '" + EscapeString(name) + "' LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
  sqlite3_finalize(stmt);
  return exists;
}

bool Database::UpdateUserTokens(const std::string& username, const std::string& token,
                                const std::string& refresh_token) {
  auto user = GetUserByUsername(username);
  if (!user || user->auth_user_id.empty()) return false;
  return UpdateUserTokensByAuthUserId(user->auth_user_id, token, refresh_token);
}

bool Database::UpdateUserTokensByAuthUserId(const std::string& auth_user_id,
                                            const std::string& token,
                                            const std::string& refresh_token) {
  if (!is_open_ || auth_user_id.empty()) return false;

  std::string sql =
      "UPDATE \"user\" SET token = '" + EscapeString(token) + "', refresh_token = '" +
      EscapeString(refresh_token) +
      "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE auth_user_id = '" +
      EscapeString(auth_user_id) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateUserInfo(const std::string& username, const User& user) {
  if (!is_open_) return false;

  User merged = user;
  if (merged.auth_user_id.empty()) {
    auto existing = GetUserByUsername(username);
    if (!existing || existing->auth_user_id.empty()) return false;
    merged.auth_user_id = existing->auth_user_id;
    if (merged.username.empty()) merged.username = existing->username;
    if (merged.password.empty()) merged.password = existing->password;
  }
  return UpsertUserByAuthUserId(merged);
}

bool Database::UpsertUserByAuthUserId(const User& user) {
  if (!is_open_ || user.auth_user_id.empty()) return false;

  User merged = user;
  auto existing = GetUserByAuthUserId(user.auth_user_id);
  if (existing) {
    if (merged.username.empty()) merged.username = existing->username;
    if (merged.password.empty()) merged.password = existing->password;
    if (merged.created_at.empty()) merged.created_at = existing->created_at;
    if (merged.token.empty()) merged.token = existing->token;
    if (merged.refresh_token.empty()) merged.refresh_token = existing->refresh_token;
    if (merged.auth_user_name.empty()) merged.auth_user_name = existing->auth_user_name;
    if (merged.phone.empty()) merged.phone = existing->phone;
    if (merged.email.empty()) merged.email = existing->email;
    if (merged.avatar.empty()) merged.avatar = existing->avatar;
    if (merged.last_login_time.empty()) merged.last_login_time = existing->last_login_time;
    if (!merged.is_set_password) merged.is_set_password = existing->is_set_password;
  }

  std::string created_at = merged.created_at.empty() ? utils::GetCurrentTimestamp() : merged.created_at;
  std::string sql =
      "INSERT INTO \"user\" (username, password, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password, updated_at) "
      "VALUES ('" +
      EscapeString(merged.username) + "', '" + EscapeString(merged.password) + "', '" +
      EscapeString(created_at) + "', '" + EscapeString(merged.token) + "', '" +
      EscapeString(merged.refresh_token) + "', '" + EscapeString(merged.auth_user_id) + "', '" +
      EscapeString(merged.auth_user_name) + "', '" + EscapeString(merged.phone) + "', '" +
      EscapeString(merged.email) + "', '" + EscapeString(merged.avatar) + "', '" +
      EscapeString(merged.last_login_time) + "', " +
      std::string(merged.is_set_password ? "1" : "0") +
      ", strftime('%Y-%m-%d %H:%M:%f','now')) "
      "ON CONFLICT(auth_user_id) DO UPDATE SET "
      "username=excluded.username, "
      "password=excluded.password, "
      "token=excluded.token, "
      "refresh_token=excluded.refresh_token, "
      "auth_user_name=excluded.auth_user_name, "
      "phone=excluded.phone, "
      "email=excluded.email, "
      "avatar=excluded.avatar, "
      "last_login_time=excluded.last_login_time, "
      "is_set_password=excluded.is_set_password, "
      "updated_at=excluded.updated_at";
  return ExecuteSql(sql);
}

std::string Database::ResolveUserDisplayName(const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return "";
  }

  auto user = GetUserByAuthUserId(auth_user_id);
  if (user && !user->auth_user_name.empty()) {
    return user->auth_user_name;
  }
  return auth_user_id;
}

// Session management
bool Database::SaveSession(const std::string& username) {
  std::string session_path = database_path::GetSessionPath();
  std::string session_dir = session_path.substr(0, session_path.find_last_of("/\\"));

  database_path::EnsureDirectoryExists(session_dir);

  std::ofstream file(session_path);
  if (!file.is_open()) return false;

  file << username;
  file.close();
  return true;
}

std::string Database::LoadSession() {
  std::string session_path = database_path::GetSessionPath();
  std::ifstream file(session_path);
  if (!file.is_open()) return "";

  std::string username;
  std::getline(file, username);
  file.close();
  return username;
}

bool Database::ClearSession() {
  std::string session_path = database_path::GetSessionPath();
  return std::remove(session_path.c_str()) == 0 || errno == ENOENT;
}

// Security Domain operations
bool Database::ReplaceVisibleUsers(const std::string& domain_code,
                                   const std::vector<VisibleUser>& visible_users,
                                   bool allow_partial) {
  if (!ExecuteSql("DELETE FROM visible_user WHERE domain_code = '" + EscapeString(domain_code) +
                  "'")) {
    return false;
  }

  for (const auto& vu : visible_users) {
    std::string visible_domain_code = vu.domain_code.empty() ? domain_code : vu.domain_code;
    if (visible_domain_code != domain_code) {
      continue;
    }
    if (!allow_partial && vu.auth_user_id.empty()) {
      continue;
    }

    std::string ins_vu =
        "INSERT INTO visible_user (domain_code, auth_user_id) VALUES ('" +
        EscapeString(domain_code) + "', '" + EscapeString(vu.auth_user_id) + "') "
        "ON CONFLICT(domain_code, auth_user_id) DO NOTHING";
    if (!ExecuteSql(ins_vu)) {
      return false;
    }
  }

  return true;
}

bool Database::AddDomain(const Domain& domain) {
  if (!is_open_) return false;
  if (domain.domain_code.empty() || domain.name.empty() || domain.creator.empty() ||
      domain.status.empty() || domain.payer.empty() || domain.public_key.empty() ||
      domain.created_at.empty() || domain.updated_at.empty()) {
    return false;
  }

  std::string sql =
      "INSERT INTO domain (domain_code, name, creator, status, payer, "
      "description, public_key, private_key, created_at, updated_at) VALUES "
      "('" +
      EscapeString(domain.domain_code) + "', '" + EscapeString(domain.name) + "', '" +
      EscapeString(domain.creator) + "', '" + EscapeString(domain.status) + "', '" +
      EscapeString(domain.payer) + "', '" + EscapeString(domain.description) + "', '" +
      EscapeString(domain.public_key) + "', '" + EscapeString(domain.private_key) + "', '" +
      EscapeString(domain.created_at) + "', '" + EscapeString(domain.updated_at) +
      "') "
      "ON CONFLICT(domain_code) DO UPDATE SET "
      "name=excluded.name, "
      "creator=excluded.creator, "
      "status=excluded.status, "
      "payer=excluded.payer, "
      "description=excluded.description, "
      "public_key=excluded.public_key, "
      "private_key=excluded.private_key, "
      "created_at=excluded.created_at, "
      "updated_at=excluded.updated_at";

  if (!ExecuteSql(sql)) {
    return false;
  }

  return ReplaceVisibleUsers(domain.domain_code, domain.visible_users, false);
}

bool Database::UpsertDomainCache(const Domain& domain) {
  if (!is_open_) return false;
  if (domain.domain_code.empty()) {
    return false;
  }

  std::string sql =
      "INSERT INTO domain (domain_code, name, creator, status, payer, "
      "description, public_key, private_key, created_at, updated_at) VALUES "
      "('" +
      EscapeString(domain.domain_code) + "', '" + EscapeString(domain.name) + "', '" +
      EscapeString(domain.creator) + "', '" + EscapeString(domain.status) + "', '" +
      EscapeString(domain.payer) + "', '" + EscapeString(domain.description) + "', '" +
      EscapeString(domain.public_key) + "', '" + EscapeString(domain.private_key) + "', '" +
      EscapeString(domain.created_at) + "', '" + EscapeString(domain.updated_at) +
      "') "
      "ON CONFLICT(domain_code) DO UPDATE SET "
      "name=excluded.name, "
      "creator=excluded.creator, "
      "status=excluded.status, "
      "payer=excluded.payer, "
      "description=excluded.description, "
      "public_key=excluded.public_key, "
      "private_key=excluded.private_key, "
      "created_at=excluded.created_at, "
      "updated_at=excluded.updated_at";

  if (!ExecuteSql(sql)) {
    return false;
  }

  return ReplaceVisibleUsers(domain.domain_code, domain.visible_users, true);
}

bool Database::UpdateDomain(const std::string& identifier, const Domain& domain) {
  if (!is_open_) return false;

  auto existing = FindDomainByIdentifier(identifier);
  if (!existing || existing->domain_code.empty() || domain.domain_code.empty() ||
      domain.name.empty() || domain.creator.empty() || domain.status.empty() ||
      domain.payer.empty() || domain.public_key.empty()) {
    return false;
  }

  std::string sql = "UPDATE domain SET domain_code = '" + EscapeString(domain.domain_code) +
                    "', name = '" + EscapeString(domain.name) + "', creator = '" +
                    EscapeString(domain.creator) + "', status = '" + EscapeString(domain.status) +
                    "', payer = '" + EscapeString(domain.payer) + "', description = '" +
                    EscapeString(domain.description) + "', public_key = '" +
                    EscapeString(domain.public_key) + "', private_key = '" +
                    EscapeString(domain.private_key) + "', created_at = '" +
                    EscapeString(domain.created_at) +
                    "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE "
                    "domain_code = '" +
                    EscapeString(existing->domain_code) + "'";

  if (!ExecuteSql(sql)) {
    return false;
  }

  if (existing->domain_code != domain.domain_code) {
    if (!ExecuteSql("UPDATE \"instance\" SET domain_code = '" + EscapeString(domain.domain_code) +
                    "' WHERE domain_code = '" + EscapeString(existing->domain_code) + "'")) {
      return false;
    }
    if (!ExecuteSql("UPDATE audit SET domain_code = '" + EscapeString(domain.domain_code) +
                    "' WHERE domain_code = '" + EscapeString(existing->domain_code) + "'")) {
      return false;
    }
    if (!ExecuteSql("DELETE FROM visible_user WHERE domain_code = '" +
                    EscapeString(existing->domain_code) + "'")) {
      return false;
    }
  }

  return ReplaceVisibleUsers(domain.domain_code, domain.visible_users, false);
}

bool Database::RemoveDomain(const std::string& identifier) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return false;
  }

  std::string domain_code = domain->domain_code;

  std::string sql_vu =
      "DELETE FROM visible_user WHERE domain_code = '" + EscapeString(domain_code) + "'";
  std::string sql_ea = "DELETE FROM audit WHERE domain_code = '" + EscapeString(domain_code) + "'";
  std::string sql_di =
      "DELETE FROM \"instance\" WHERE domain_code = '" + EscapeString(domain_code) + "'";
  std::string sql_domain =
      "DELETE FROM domain WHERE domain_code = '" + EscapeString(domain_code) + "'";

  return ExecuteSql(sql_vu) && ExecuteSql(sql_ea) && ExecuteSql(sql_di) && ExecuteSql(sql_domain);
}

std::vector<Domain> Database::GetDomains(const std::string& status_filter) {
  std::vector<Domain> domains;
  if (!is_open_) return domains;

  std::string sql =
      "SELECT domain_code, name, creator, status, payer, description, "
      "public_key, private_key, created_at, updated_at FROM domain";
  if (!status_filter.empty()) {
    sql += " WHERE status = '" + EscapeString(status_filter) + "'";
  }
  sql += " ORDER BY created_at DESC";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return domains;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    Domain domain = ReadDomain(stmt);

    if (!domain.domain_code.empty()) {
      std::string vu_sql =
          "SELECT domain_code, auth_user_id FROM visible_user WHERE domain_code = '" +
          EscapeString(domain.domain_code) + "'";
      sqlite3_stmt* vu_stmt;
      if (sqlite3_prepare_v2(db_, vu_sql.c_str(), -1, &vu_stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(vu_stmt) == SQLITE_ROW) {
          domain.visible_users.push_back(ReadVisibleUser(vu_stmt));
        }
        sqlite3_finalize(vu_stmt);
      }
    }

    domains.push_back(domain);
  }

  sqlite3_finalize(stmt);
  return domains;
}

std::unique_ptr<Domain> Database::FindDomainByIdentifier(const std::string& identifier,
                                                         std::string* error) {
  if (!is_open_) return nullptr;
  if (error) {
    error->clear();
  }
  if (identifier.empty()) {
    return nullptr;
  }

  std::string exact_sql =
      "SELECT domain_code, name, creator, status, payer, description, "
      "public_key, private_key, created_at, updated_at FROM domain WHERE "
      "domain_code = '" + EscapeString(identifier) + "' OR public_key = '" + EscapeString(identifier) +
      "' ORDER BY CASE "
      "WHEN domain_code = '" + EscapeString(identifier) + "' THEN 1 "
      "ELSE 2 END LIMIT 1";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, exact_sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<Domain> domain;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    domain = std::make_unique<Domain>(ReadDomain(stmt));
  }
  sqlite3_finalize(stmt);
  if (domain) {
    return domain;
  }

  std::string name_sql =
      "SELECT domain_code, name, creator, status, payer, description, "
      "public_key, private_key, created_at, updated_at FROM domain WHERE name = '" +
      EscapeString(identifier) + "' ORDER BY created_at DESC, domain_code DESC";
  if (sqlite3_prepare_v2(db_, name_sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  int matches = 0;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    ++matches;
    if (matches == 1) {
      domain = std::make_unique<Domain>(ReadDomain(stmt));
    } else {
      domain.reset();
      break;
    }
  }
  sqlite3_finalize(stmt);

  if (matches > 1 && error) {
    *error = "安全域名称存在多条匹配，请使用安全域编号或公钥";
  }
  return domain;
}

std::unique_ptr<Domain> Database::GetDomain(const std::string& identifier) {
  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return nullptr;
  }

  std::string domain_code = domain->domain_code;

  // Load visible users
  {
    std::string vu_sql =
        "SELECT domain_code, auth_user_id FROM visible_user WHERE domain_code = '" +
        EscapeString(domain_code) + "'";
    sqlite3_stmt* vu_stmt;
    if (sqlite3_prepare_v2(db_, vu_sql.c_str(), -1, &vu_stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(vu_stmt) == SQLITE_ROW) {
        domain->visible_users.push_back(ReadVisibleUser(vu_stmt));
      }
      sqlite3_finalize(vu_stmt);
    }
  }

  // Load instances
  domain->instances = GetDomainInstances(domain_code);

  // Load audits
  {
    std::string sql =
        "SELECT apply_code, apply_type, instance_code, domain_code, "
        "applicant, file_count, total_file_size, status, apply_time, reason, "
        "file_paths "
        "FROM audit WHERE domain_code = '" +
        EscapeString(domain_code) + "' ORDER BY apply_time DESC";
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        domain->audits.push_back(ReadAudit(stmt));
      }
      sqlite3_finalize(stmt);
    }
  }

  return domain;
}

bool Database::UpdateDomainStatus(const std::string& identifier, const std::string& status) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return false;
  }

  std::string sql = "UPDATE domain SET status = '" + EscapeString(status) +
                    "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE "
                    "domain_code = '" +
                    EscapeString(domain->domain_code) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateDomainStatusAndDescription(const std::string& identifier,
                                                const std::string& status,
                                                const std::string& description) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return false;
  }

  std::string sql = "UPDATE domain SET status = '" + EscapeString(status) + "', description = '" +
                    EscapeString(description) +
                    "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE "
                    "domain_code = '" +
                    EscapeString(domain->domain_code) + "'";
  return ExecuteSql(sql);
}

// Instance operations
bool Database::SaveDomainInstance(DomainInstance& detail) {
  if (!is_open_) return false;
  if (detail.instance_code.empty() || detail.domain_code.empty() || detail.status.empty() ||
      detail.name.empty() || detail.creator.empty()) {
    return false;
  }

  std::string extra_json = detail.extra;
  std::string sql =
      "INSERT INTO \"instance\" (instance_code, domain_code, status, name, creator, disk_partition, "
      "created_at, volumn_id, volumn_size, auth_file, acl, extra) VALUES (";
  sql += "'" + EscapeString(detail.instance_code) + "', '" + EscapeString(detail.domain_code) +
         "', '" + EscapeString(detail.status) + "', '" + EscapeString(detail.name) + "', '" +
         EscapeString(detail.creator) + "', '" + EscapeString(detail.disk_partition) + "', '" +
         EscapeString(detail.created_at) + "', '" + EscapeString(detail.volume_id) + "', " +
         std::to_string(detail.volume_size) + ", '" + EscapeString(detail.auth_file) + "', '" +
         EscapeString(detail.acl) + "', '" + EscapeString(extra_json) + "') "
         "ON CONFLICT(instance_code) DO UPDATE SET "
         "domain_code=excluded.domain_code, "
         "status=excluded.status, "
         "name=excluded.name, "
         "creator=excluded.creator, "
         "disk_partition=excluded.disk_partition, "
         "created_at=excluded.created_at, "
         "volumn_id=excluded.volumn_id, "
         "volumn_size=excluded.volumn_size, "
         "auth_file=excluded.auth_file, "
         "acl=excluded.acl, "
         "extra=excluded.extra";

  if (!ExecuteSql(sql)) {
    return false;
  }
  return true;
}

bool Database::UpdateDomainInstanceAuthFileAndAclByCode(const std::string& instance_code,
                                                        const std::string& auth_file,
                                                        const std::string& acl) {
  if (!is_open_ || instance_code.empty()) return false;

  std::string sql = "UPDATE \"instance\" SET auth_file = '" + EscapeString(auth_file) +
                    "', acl = '" + EscapeString(acl) + "' WHERE instance_code = '" +
                    EscapeString(instance_code) + "'";
  return ExecuteSql(sql);
}

std::unique_ptr<DomainInstance> Database::GetDomainInstance(const std::string& identifier,
                                                            std::string* error) {
  if (!is_open_) return nullptr;
  if (error) {
    error->clear();
  }
  if (identifier.empty()) {
    return nullptr;
  }

  std::string exact_sql =
      "SELECT instance_code, domain_code, status, name, creator, disk_partition, "
      "created_at, volumn_id, volumn_size, auth_file, acl, extra FROM \"instance\" WHERE "
      "instance_code = '" + EscapeString(identifier) + "' LIMIT 1";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, exact_sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<DomainInstance> detail;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    detail = std::make_unique<DomainInstance>(ReadDomainInstance(stmt));
  }
  sqlite3_finalize(stmt);

  if (!detail) {
    std::string name_sql =
        "SELECT instance_code, domain_code, status, name, creator, disk_partition, "
        "created_at, volumn_id, volumn_size, auth_file, acl, extra FROM \"instance\" WHERE name = '" +
        EscapeString(identifier) + "' ORDER BY created_at DESC, instance_code DESC";
    if (sqlite3_prepare_v2(db_, name_sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
      return nullptr;
    }

    int matches = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      ++matches;
      if (matches == 1) {
        detail = std::make_unique<DomainInstance>(ReadDomainInstance(stmt));
      } else {
        detail.reset();
        break;
      }
    }
    sqlite3_finalize(stmt);
    if (matches > 1 && error) {
      *error = "实例名称存在多条匹配，请使用实例编号";
    }
  }

  if (detail) {
    detail->audits = GetAudits(detail->instance_code, -1);
  }
  return detail;
}

std::vector<DomainInstance> Database::GetDomainInstances(const std::string& domain_code,
                                                         const std::string& status_filter) {
  std::vector<DomainInstance> instances;
  if (!is_open_) return instances;

  std::string sql =
      "SELECT instance_code, domain_code, status, name, creator, disk_partition, "
      "created_at, volumn_id, volumn_size, auth_file, acl, extra FROM \"instance\"";

  std::vector<std::string> conditions;
  if (!domain_code.empty()) {
    conditions.push_back("domain_code = '" + EscapeString(domain_code) + "'");
  }
  if (!status_filter.empty()) {
    conditions.push_back("status = '" + EscapeString(status_filter) + "'");
  }

  if (!conditions.empty()) {
    sql += " WHERE " + conditions[0];
    for (size_t i = 1; i < conditions.size(); ++i) {
      sql += " AND " + conditions[i];
    }
  }

  sql += " ORDER BY created_at DESC";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return instances;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    instances.push_back(ReadDomainInstance(stmt));
  }

  sqlite3_finalize(stmt);
  return instances;
}

bool Database::IsVolumeIdUsed(const std::string& volume_id, bool* query_ok) {
  if (query_ok) *query_ok = false;
  if (!is_open_ || volume_id.empty()) return false;

  const char* sql = "SELECT 1 FROM \"instance\" WHERE volumn_id = ? LIMIT 1";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  sqlite3_bind_text(stmt, 1, volume_id.c_str(), -1, SQLITE_TRANSIENT);
  int rc = sqlite3_step(stmt);
  bool used = (rc == SQLITE_ROW);
  if (query_ok) {
    *query_ok = (rc == SQLITE_ROW || rc == SQLITE_DONE);
  }
  sqlite3_finalize(stmt);
  return used;
}

std::string Database::GetInstanceCodeByVolumeId(const std::string& volume_id) {
  if (!is_open_ || volume_id.empty()) return "";

  const char* sql =
      "SELECT instance_code FROM \"instance\" WHERE volumn_id = ? ORDER BY created_at "
      "DESC LIMIT 1";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return "";
  }

  sqlite3_bind_text(stmt, 1, volume_id.c_str(), -1, SQLITE_TRANSIENT);
  std::string instance_code;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    const char* val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    instance_code = val ? val : "";
  }
  sqlite3_finalize(stmt);
  return instance_code;
}

std::string Database::GetDiskPartitionByVolumeId(const std::string& volume_id) {
  if (!is_open_ || volume_id.empty()) return "";

  const char* sql =
      "SELECT disk_partition FROM \"instance\" WHERE volumn_id = ? ORDER BY "
      "created_at DESC LIMIT 1";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return "";
  }

  sqlite3_bind_text(stmt, 1, volume_id.c_str(), -1, SQLITE_TRANSIENT);
  std::string disk_partition;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    const char* val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    disk_partition = val ? val : "";
  }
  sqlite3_finalize(stmt);
  return disk_partition;
}

bool Database::UpdateInstanceStatusByCode(const std::string& instance_code,
                                          const std::string& status) {
  if (!is_open_ || instance_code.empty()) return false;

  std::string sql = "UPDATE \"instance\" SET status = '" + EscapeString(status) +
                    "' WHERE instance_code = '" + EscapeString(instance_code) + "'";
  return ExecuteSql(sql);
}

bool Database::DeleteInstanceByCode(const std::string& instance_code) {
  if (!is_open_ || instance_code.empty()) return false;

  std::string sql1 =
      "DELETE FROM \"instance\" WHERE instance_code = '" + EscapeString(instance_code) + "'";
  std::string sql3 = "DELETE FROM audit WHERE instance_code = '" + EscapeString(instance_code) +
                     "'";

  return ExecuteSql(sql1) && ExecuteSql(sql3);
}

// Audit operations
bool Database::CreateAudit(Audit& audit) {
  if (!is_open_) return false;

  std::string domain_code_val = audit.domain_code;
  std::string applicant_val = audit.applicant;
  if (audit.apply_code.empty() || audit.instance_code.empty() || audit.status.empty() ||
      audit.apply_time.empty()) {
    return false;
  }

  if (domain_code_val.empty() || applicant_val.empty()) {
    auto instance = GetDomainInstance(audit.instance_code);
    if (!instance || instance->domain_code.empty()) {
      return false;
    }
    if (domain_code_val.empty()) {
      domain_code_val = instance->domain_code;
    }
    if (applicant_val.empty()) {
      applicant_val = instance->creator;
    }
  }

  std::string file_paths_json = json_helper::FileItemsToJsonArray(audit.file_items);
  std::string reason_value = NormalizeNullableText(audit.reason);

  std::string sql =
      "INSERT INTO audit (apply_code, apply_type, instance_code, domain_code, applicant, file_count, "
      "total_file_size, status, apply_time, reason, file_paths) VALUES (";
  sql += "'" + EscapeString(audit.apply_code) + "', " + std::to_string(audit.apply_type) + ", '" +
         EscapeString(audit.instance_code) + "', '" + EscapeString(domain_code_val) + "', '" +
         EscapeString(applicant_val) + "', " + std::to_string(audit.file_count) + ", " +
         std::to_string(audit.total_file_size) + ", '" + EscapeString(audit.status) + "', '" +
         EscapeString(audit.apply_time) + "', '" + EscapeString(reason_value) + "', '" +
         EscapeString(file_paths_json) + "') "
         "ON CONFLICT(apply_code) DO UPDATE SET "
         "apply_type=excluded.apply_type, "
         "instance_code=excluded.instance_code, "
         "domain_code=excluded.domain_code, "
         "applicant=excluded.applicant, "
         "file_count=excluded.file_count, "
         "total_file_size=excluded.total_file_size, "
         "status=excluded.status, "
         "apply_time=excluded.apply_time, "
         "reason=excluded.reason, "
         "file_paths=excluded.file_paths";

  if (!ExecuteSql(sql)) {
    return false;
  }
  audit.domain_code = domain_code_val;
  audit.applicant = applicant_val;
  return true;
}

std::unique_ptr<Audit> Database::GetAuditByApplyCode(const std::string& apply_code) {
  if (!is_open_ || apply_code.empty()) return nullptr;

  std::string sql =
      "SELECT apply_code, apply_type, instance_code, domain_code, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM audit WHERE apply_code = '" +
      EscapeString(apply_code) + "' LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<Audit> request;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    request = std::make_unique<Audit>(ReadAudit(stmt));
  }

  sqlite3_finalize(stmt);
  return request;
}

std::vector<Audit> Database::GetAudits(const std::string& instance_code, int apply_type) {
  std::vector<Audit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT apply_code, apply_type, instance_code, domain_code, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM audit";
  std::vector<std::string> conditions;
  if (!instance_code.empty()) {
    conditions.push_back("instance_code = '" + EscapeString(instance_code) + "'");
  }
  if (apply_type >= 0) {
    conditions.push_back("apply_type = " + std::to_string(apply_type));
  }
  if (!conditions.empty()) {
    sql += " WHERE ";
    for (size_t i = 0; i < conditions.size(); ++i) {
      if (i > 0) {
        sql += " AND ";
      }
      sql += conditions[i];
    }
  }
  sql += " ORDER BY apply_time DESC";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return requests;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    requests.push_back(ReadAudit(stmt));
  }

  sqlite3_finalize(stmt);
  return requests;
}

bool Database::UpdateAuditStatusByApplyCode(const std::string& apply_code,
                                            const std::string& status) {
  if (!is_open_ || apply_code.empty()) return false;

  std::string sql = "UPDATE audit SET status = '" + EscapeString(status) +
                    "' WHERE apply_code = '" + EscapeString(apply_code) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateAuditFileItemsByApplyCode(const std::string& apply_code,
                                               const std::vector<FileItem>& items) {
  if (!is_open_ || apply_code.empty()) return false;

  std::string file_paths_json = json_helper::FileItemsToJsonArray(items);
  std::string sql = "UPDATE audit SET file_paths = '" + EscapeString(file_paths_json) +
                    "' WHERE apply_code = '" + EscapeString(apply_code) + "'";
  return ExecuteSql(sql);
}

std::vector<Audit> Database::GetPendingAudits(const std::string& domain_code) {
  std::vector<Audit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT apply_code, apply_type, instance_code, domain_code, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM audit WHERE status = '待审核'";
  if (!domain_code.empty()) {
    sql += " AND domain_code = '" + EscapeString(domain_code) + "'";
  }
  sql += " ORDER BY apply_time DESC";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return requests;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    requests.push_back(ReadAudit(stmt));
  }

  sqlite3_finalize(stmt);
  return requests;
}

// Message operations
bool Database::AddMessage(const Message& message) {
  if (!is_open_) return false;
  if (message.recipient.empty() || message.message_code.empty() || message.content.empty() ||
      message.created_at.empty()) {
    return false;
  }

  std::string sql =
      "INSERT INTO message (recipient, message_code, content, read, created_at, extra_info) "
      "VALUES ('" +
      EscapeString(message.recipient) + "', '" + EscapeString(message.message_code) + "', '" +
      EscapeString(message.content) + "', " + (message.read ? "1" : "0") + ", '" +
      EscapeString(message.created_at) + "', '" + EscapeString(message.extra_info) +
      "') ON CONFLICT(message_code) DO UPDATE SET "
      "recipient=excluded.recipient, "
      "content=excluded.content, "
      "read=excluded.read, "
      "created_at=excluded.created_at, "
      "extra_info=excluded.extra_info";
  return ExecuteSql(sql);
}

std::vector<Message> Database::GetMessages(const std::string& recipient, const std::string& filter) {
  std::vector<Message> messages;
  if (!is_open_) return messages;

  std::string sql =
      "SELECT recipient, message_code, content, read, created_at, extra_info "
      "FROM message WHERE recipient = '" +
      EscapeString(recipient) + "'";
  if (filter == "unread") {
    sql += " AND read = 0";
  }
  sql += " ORDER BY created_at DESC";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return messages;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    messages.push_back(ReadMessage(stmt));
  }
  sqlite3_finalize(stmt);
  return messages;
}

std::unique_ptr<Message> Database::GetMessageByCode(const std::string& message_code) {
  if (!is_open_ || message_code.empty()) return nullptr;

  std::string sql =
      "SELECT recipient, message_code, content, read, created_at, extra_info "
      "FROM message WHERE message_code = '" +
      EscapeString(message_code) + "' LIMIT 1";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<Message> msg;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    msg = std::make_unique<Message>(ReadMessage(stmt));
  }
  sqlite3_finalize(stmt);
  return msg;
}

std::unique_ptr<Message> Database::GetMessageByCode(const std::string& recipient,
                                                    const std::string& message_code) {
  auto msg = GetMessageByCode(message_code);
  if (!msg) {
    return nullptr;
  }
  if (!recipient.empty() && msg->recipient != recipient) {
    return nullptr;
  }
  return msg;
}

bool Database::MarkMessageAsReadByCode(const std::string& message_code) {
  if (!is_open_ || message_code.empty()) return false;

  std::string sql =
      "UPDATE message SET read = 1 WHERE message_code = '" + EscapeString(message_code) + "'";
  return ExecuteSql(sql);
}

int Database::MarkAllMessagesAsRead(const std::string& recipient) {
  if (!is_open_) return 0;

  int count = 0;
  std::string count_sql =
      "SELECT COUNT(*) FROM message WHERE read = 0 AND recipient = '" + EscapeString(recipient) +
      "'";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, count_sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      count = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
  }

  ExecuteSql("UPDATE message SET read = 1 WHERE recipient = '" + EscapeString(recipient) + "'");
  return count;
}

bool Database::DeleteMessageByCode(const std::string& message_code) {
  if (!is_open_ || message_code.empty()) return false;

  std::string sql =
      "DELETE FROM message WHERE message_code = '" + EscapeString(message_code) + "'";
  return ExecuteSql(sql);
}

int Database::GetUnreadCount(const std::string& recipient) {
  if (!is_open_) return 0;

  int count = 0;
  std::string sql =
      "SELECT COUNT(*) FROM message WHERE read = 0 AND recipient = '" + EscapeString(recipient) +
      "'";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      count = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
  }
  return count;
}

// Audit operations
std::vector<DomainInstance> Database::GetPendingInstances(const std::string& creator_username) {
  std::vector<DomainInstance> instances;
  if (!is_open_) return instances;

  std::string sql =
      "SELECT i.instance_code, i.domain_code, i.status, i.name, i.creator, "
      "i.disk_partition, i.created_at, i.volumn_id, i.volumn_size, i.auth_file, i.acl, i.extra "
      "FROM \"instance\" i JOIN domain d ON i.domain_code = d.domain_code "
      "WHERE i.status = '待审核' AND d.creator = '" +
      EscapeString(creator_username) + "'";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return instances;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    instances.push_back(ReadDomainInstance(stmt));
  }
  sqlite3_finalize(stmt);
  return instances;
}

std::vector<Audit> Database::GetPendingApplyAuditsForCreator(const std::string& creator_username,
                                                             int apply_type) {
  std::vector<Audit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT e.apply_code, e.apply_type, e.instance_code, e.domain_code, e.applicant, "
      "e.file_count, e.total_file_size, e.status, e.apply_time, e.reason, e.file_paths "
      "FROM audit e JOIN domain d ON e.domain_code = d.domain_code "
      "WHERE e.status = '待审核' AND d.creator = '" +
      EscapeString(creator_username) + "'";
  if (apply_type >= 0) {
    sql += " AND e.apply_type = " + std::to_string(apply_type);
  }
  sql += " ORDER BY e.apply_time DESC";

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return requests;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    requests.push_back(ReadAudit(stmt));
  }
  sqlite3_finalize(stmt);
  return requests;
}

namespace {
bool IsSafeIdentifier(const std::string& name) {
  if (name.empty()) return false;
  auto is_alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  auto is_digit = [](char c) { return (c >= '0' && c <= '9'); };
  if (!(is_alpha(name.front()) || name.front() == '_')) return false;
  for (char c : name) {
    if (!(is_alpha(c) || is_digit(c) || c == '_')) return false;
  }
  return true;
}

std::string ColumnValueAsString(sqlite3_stmt* stmt, int index) {
  int type = sqlite3_column_type(stmt, index);
  switch (type) {
    case SQLITE_NULL:
      return "NULL";
    case SQLITE_INTEGER: {
      sqlite3_int64 v = sqlite3_column_int64(stmt, index);
      return std::to_string(static_cast<long long>(v));
    }
    case SQLITE_FLOAT: {
      double v = sqlite3_column_double(stmt, index);
      std::ostringstream oss;
      oss << v;
      return oss.str();
    }
    case SQLITE_BLOB: {
      int bytes = sqlite3_column_bytes(stmt, index);
      return "<BLOB " + std::to_string(bytes) + " bytes>";
    }
    case SQLITE_TEXT:
    default: {
      const unsigned char* text = sqlite3_column_text(stmt, index);
      return text ? reinterpret_cast<const char*>(text) : "";
    }
  }
}
}  // namespace

bool Database::GetTableData(const std::string& table, std::vector<std::string>& columns,
                            std::vector<std::vector<std::string>>& rows) {
  if (!is_open_ || !IsSafeIdentifier(table)) return false;

  columns.clear();
  rows.clear();

  std::string pragma_sql = "PRAGMA table_info(\"" + table + "\")";
  sqlite3_stmt* pragma_stmt;
  if (sqlite3_prepare_v2(db_, pragma_sql.c_str(), -1, &pragma_stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  while (sqlite3_step(pragma_stmt) == SQLITE_ROW) {
    const unsigned char* name = sqlite3_column_text(pragma_stmt, 1);
    if (name) {
      columns.emplace_back(reinterpret_cast<const char*>(name));
    }
  }
  sqlite3_finalize(pragma_stmt);

  if (columns.empty()) {
    return false;
  }

  std::string sql = "SELECT * FROM \"" + table + "\"";
  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  int col_count = sqlite3_column_count(stmt);
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    std::vector<std::string> row;
    row.reserve(col_count);
    for (int i = 0; i < col_count; ++i) {
      row.push_back(ColumnValueAsString(stmt, i));
    }
    rows.push_back(std::move(row));
  }

  sqlite3_finalize(stmt);
  return true;
}

bool Database::ListTables(std::vector<std::string>& tables) {
  if (!is_open_) return false;
  tables.clear();

  const char* sql =
      "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE "
      "'sqlite_%' ORDER BY name";
  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    const unsigned char* name = sqlite3_column_text(stmt, 0);
    if (name) {
      tables.emplace_back(reinterpret_cast<const char*>(name));
    }
  }

  sqlite3_finalize(stmt);
  return true;
}
