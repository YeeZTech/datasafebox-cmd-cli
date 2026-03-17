#include "database.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include "database_path.h"
#include "utils/json_helper.h"

namespace {
constexpr int kSchemaVersion = 2;

bool IsNullLiteral(const std::string& value) { return value == "null"; }

std::string NormalizeNullableText(const std::string& value) {
  return IsNullLiteral(value) ? "" : value;
}

std::string ColumnText(sqlite3_stmt* stmt, int index) {
  const char* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, index));
  return text ? text : "";
}

VisibleUser ReadVisibleUser(sqlite3_stmt* stmt) {
  VisibleUser user;
  user.id = sqlite3_column_int64(stmt, 0);
  user.domain_code = ColumnText(stmt, 1);
  user.account = ColumnText(stmt, 2);
  user.auth_user_id = ColumnText(stmt, 3);
  user.auth_user_name = ColumnText(stmt, 4);
  return user;
}

Domain ReadDomain(sqlite3_stmt* stmt) {
  Domain domain;
  domain.id = sqlite3_column_int64(stmt, 0);
  domain.domain_code = ColumnText(stmt, 1);
  domain.name = ColumnText(stmt, 2);
  domain.creator = ColumnText(stmt, 3);
  domain.status = ColumnText(stmt, 4);
  domain.payer = ColumnText(stmt, 5);
  domain.description = ColumnText(stmt, 6);
  domain.public_key = ColumnText(stmt, 7);
  domain.private_key = ColumnText(stmt, 8);
  domain.created_at = ColumnText(stmt, 9);
  domain.updated_at = ColumnText(stmt, 10);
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
  instance.id = sqlite3_column_int64(stmt, 0);
  instance.instance_code = ColumnText(stmt, 1);
  instance.domain_code = ColumnText(stmt, 2);
  instance.status = ColumnText(stmt, 3);
  instance.name = ColumnText(stmt, 4);
  instance.creator = ColumnText(stmt, 5);
  instance.disk_partition = ColumnText(stmt, 6);
  instance.created_at = ColumnText(stmt, 7);
  instance.volume_id = ColumnText(stmt, 8);
  instance.volume_size = sqlite3_column_int64(stmt, 9);
  instance.auth_file = ColumnText(stmt, 10);
  instance.acl = ColumnText(stmt, 11);
  instance.extra = ColumnText(stmt, 12);
  PopulateWhitelist(instance);
  return instance;
}

ExportAudit ReadExportAudit(sqlite3_stmt* stmt) {
  ExportAudit audit;
  audit.id = sqlite3_column_int64(stmt, 0);
  audit.apply_code = ColumnText(stmt, 1);
  audit.apply_type = sqlite3_column_int(stmt, 2);
  audit.instance_code = ColumnText(stmt, 3);
  audit.domain_code = ColumnText(stmt, 4);
  audit.applicant = ColumnText(stmt, 5);
  audit.file_count = sqlite3_column_int(stmt, 6);
  audit.total_file_size = sqlite3_column_int64(stmt, 7);
  audit.status = ColumnText(stmt, 8);
  audit.apply_time = ColumnText(stmt, 9);
  audit.reason = ColumnText(stmt, 10);
  std::string file_paths = ColumnText(stmt, 11);
  if (!file_paths.empty()) {
    audit.file_items = json_helper::JsonArrayToFileItems(file_paths);
  }
  return audit;
}

Message ReadMessage(sqlite3_stmt* stmt) {
  Message msg;
  msg.id = sqlite3_column_int64(stmt, 0);
  msg.recipient = ColumnText(stmt, 1);
  msg.message_code = ColumnText(stmt, 2);
  msg.content = ColumnText(stmt, 3);
  msg.read = sqlite3_column_int(stmt, 4) == 1;
  msg.created_at = ColumnText(stmt, 5);
  msg.extra_info = ColumnText(stmt, 6);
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
  if (NeedsSchemaReset()) {
    return ResetSchema();
  }
  return true;
}

bool Database::TableExists(const std::string& table) {
  if (!db_ || table.empty()) return false;

  const char* sql = "SELECT 1 FROM sqlite_master WHERE type='table' AND name = ? LIMIT 1";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  sqlite3_bind_text(stmt, 1, table.c_str(), -1, SQLITE_TRANSIENT);
  bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
  sqlite3_finalize(stmt);
  return exists;
}

int Database::GetSchemaVersion() {
  if (!db_) return 0;

  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, "PRAGMA user_version", -1, &stmt, nullptr) != SQLITE_OK) {
    return 0;
  }

  int version = 0;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    version = sqlite3_column_int(stmt, 0);
  }
  sqlite3_finalize(stmt);
  return version;
}

bool Database::SetSchemaVersion(int version) {
  return ExecuteSql("PRAGMA user_version = " + std::to_string(version));
}

bool Database::NeedsSchemaReset() {
  if (!db_) return false;

  if (GetSchemaVersion() != kSchemaVersion) {
    return true;
  }

  const std::vector<std::string> old_tables = {
      "domain_instance", "users", "export_audit", "messages",
      "sync_state",      "sync_object_version", "sync_outbox"};
  for (const auto& table : old_tables) {
    if (TableExists(table)) {
      return true;
    }
  }

  const std::vector<std::string> required_tables = {
      "domain", "visible_user", "instance", "user", "audit", "message"};
  for (const auto& table : required_tables) {
    if (!TableExists(table)) {
      return true;
    }
  }

  return false;
}

bool Database::ResetSchema() {
  const char* schema_sql = R"(
        BEGIN IMMEDIATE;
        DROP TABLE IF EXISTS domain;
        DROP TABLE IF EXISTS visible_user;
        DROP TABLE IF EXISTS domain_instance;
        DROP TABLE IF EXISTS "instance";
        DROP TABLE IF EXISTS users;
        DROP TABLE IF EXISTS "user";
        DROP TABLE IF EXISTS export_audit;
        DROP TABLE IF EXISTS audit;
        DROP TABLE IF EXISTS messages;
        DROP TABLE IF EXISTS message;
        DROP TABLE IF EXISTS sync_state;
        DROP TABLE IF EXISTS sync_object_version;
        DROP TABLE IF EXISTS sync_outbox;

        CREATE TABLE domain(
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

        CREATE TABLE visible_user(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            domain_code TEXT NOT NULL,
            account TEXT NOT NULL,
            auth_user_id TEXT NOT NULL,
            auth_user_name TEXT NOT NULL,
            UNIQUE(domain_code, account)
        );

        CREATE TABLE "instance"(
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

        CREATE TABLE "user"(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT NOT NULL,
            password TEXT NOT NULL,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP,
            token TEXT,
            refresh_token TEXT,
            auth_user_id TEXT UNIQUE,
            auth_user_name TEXT,
            phone TEXT,
            email TEXT,
            avatar TEXT,
            last_login_time TEXT,
            is_set_password INTEGER DEFAULT 0,
            updated_at TEXT
        );

        CREATE TABLE audit(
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

        CREATE TABLE message(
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

  return SetSchemaVersion(kSchemaVersion);
}

// User operations
bool Database::RegisterUser(const std::string& username, const std::string& password) {
  if (!is_open_) return false;

  std::string sql = "INSERT INTO \"user\" (username, password) VALUES ('" +
                    EscapeString(username) +
                    "', '" + EscapeString(password) + "')";
  return ExecuteSql(sql);
}

std::unique_ptr<User> Database::LoginUser(const std::string& username,
                                          const std::string& password) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, username, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password "
      "FROM \"user\" WHERE username = '" +
      EscapeString(username) + "' AND password = '" + EscapeString(password) + "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<User> user;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    user = std::make_unique<User>();
    user->id = sqlite3_column_int(stmt, 0);
    user->username = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    user->created_at = created_at ? created_at : "";
    const char* token = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    user->token = token ? token : "";
    const char* refresh_token = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    user->refresh_token = refresh_token ? refresh_token : "";
    const char* auth_user_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    user->auth_user_id = auth_user_id ? auth_user_id : "";
    const char* auth_user_name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    user->auth_user_name = auth_user_name ? auth_user_name : "";
    const char* phone = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    user->phone = phone ? phone : "";
    const char* email = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    user->email = email ? email : "";
    const char* avatar = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    user->avatar = avatar ? avatar : "";
    const char* last_login_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    user->last_login_time = last_login_time ? last_login_time : "";
    user->is_set_password = sqlite3_column_int(stmt, 11) == 1;
  }

  sqlite3_finalize(stmt);
  return user;
}

std::unique_ptr<User> Database::GetUserByUsername(const std::string& username) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, username, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password "
      "FROM \"user\" WHERE username = '" +
      EscapeString(username) + "' ORDER BY id DESC LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<User> user;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    user = std::make_unique<User>();
    user->id = sqlite3_column_int(stmt, 0);
    user->username = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    user->created_at = created_at ? created_at : "";
    const char* token = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    user->token = token ? token : "";
    const char* refresh_token = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    user->refresh_token = refresh_token ? refresh_token : "";
    const char* auth_user_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    user->auth_user_id = auth_user_id ? auth_user_id : "";
    const char* auth_user_name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    user->auth_user_name = auth_user_name ? auth_user_name : "";
    const char* phone = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    user->phone = phone ? phone : "";
    const char* email = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    user->email = email ? email : "";
    const char* avatar = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    user->avatar = avatar ? avatar : "";
    const char* last_login_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    user->last_login_time = last_login_time ? last_login_time : "";
    user->is_set_password = sqlite3_column_int(stmt, 11) == 1;
  }

  sqlite3_finalize(stmt);
  return user;
}

bool Database::UserExists(const std::string& username) {
  if (!is_open_) return false;

  std::string sql = "SELECT id FROM \"user\" WHERE LOWER(username) = LOWER('" +
                    EscapeString(username) + "') LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
  sqlite3_finalize(stmt);
  return exists;
}

bool Database::UpdateUserTokens(int user_id, const std::string& token,
                                const std::string& refresh_token) {
  if (!is_open_ || user_id <= 0) return false;

  std::string sql =
      "UPDATE \"user\" SET token = '" + EscapeString(token) + "', refresh_token = '" +
      EscapeString(refresh_token) +
      "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE id = " + std::to_string(user_id);
  return ExecuteSql(sql);
}

bool Database::UpdateUserInfo(int user_id, const User& user) {
  if (!is_open_ || user_id <= 0) return false;

  std::string sql =
      "UPDATE \"user\" SET auth_user_id = '" + EscapeString(user.auth_user_id) +
      "', auth_user_name = '" + EscapeString(user.auth_user_name) + "', phone = '" +
      EscapeString(user.phone) + "', email = '" + EscapeString(user.email) + "', avatar = '" +
      EscapeString(user.avatar) + "', last_login_time = '" + EscapeString(user.last_login_time) +
      "', is_set_password = " + std::string(user.is_set_password ? "1" : "0") +
      ", updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE id = " + std::to_string(user_id);
  return ExecuteSql(sql);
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

  if (!ExecuteSql("DELETE FROM visible_user WHERE domain_code = '" +
                  EscapeString(domain.domain_code) + "'")) {
    return false;
  }

  for (const auto& vu : domain.visible_users) {
    if (vu.domain_code.empty() ? domain.domain_code.empty()
                               : vu.domain_code != domain.domain_code) {
      continue;
    }
    if (vu.account.empty() || vu.auth_user_id.empty() || vu.auth_user_name.empty()) {
      continue;
    }
    std::string ins_vu =
        "INSERT INTO visible_user (domain_code, account, auth_user_id, "
        "auth_user_name) VALUES ('" +
        EscapeString(domain.domain_code) + "', '" + EscapeString(vu.account) + "', '" +
        EscapeString(vu.auth_user_id) + "', '" + EscapeString(vu.auth_user_name) +
        "') "
        "ON CONFLICT(domain_code, account) DO UPDATE SET "
        "auth_user_id=excluded.auth_user_id, "
        "auth_user_name=excluded.auth_user_name";
    if (!ExecuteSql(ins_vu)) {
      return false;
    }
  }

  return true;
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
  } else if (!ExecuteSql("DELETE FROM visible_user WHERE domain_code = '" +
                         EscapeString(domain.domain_code) + "'")) {
    return false;
  }

  for (const auto& vu : domain.visible_users) {
    if (vu.account.empty() || vu.auth_user_id.empty() || vu.auth_user_name.empty()) {
      continue;
    }
    std::string ins_vu =
        "INSERT OR REPLACE INTO visible_user (domain_code, account, "
        "auth_user_id, auth_user_name) VALUES ('" +
        EscapeString(domain.domain_code) + "', '" + EscapeString(vu.account) + "', '" +
        EscapeString(vu.auth_user_id) + "', '" + EscapeString(vu.auth_user_name) + "')";
    if (!ExecuteSql(ins_vu)) {
      return false;
    }
  }

  return true;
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
      "SELECT id, domain_code, name, creator, status, payer, description, "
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
          "SELECT id, domain_code, account, auth_user_id, auth_user_name FROM visible_user "
          "WHERE domain_code = '" +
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
      "SELECT id, domain_code, name, creator, status, payer, description, "
      "public_key, private_key, created_at, updated_at FROM domain WHERE "
      "id = '" +
      EscapeString(identifier) + "' OR domain_code = '" + EscapeString(identifier) +
      "' OR public_key = '" + EscapeString(identifier) +
      "' ORDER BY CASE "
      "WHEN id = '" +
      EscapeString(identifier) + "' THEN 1 "
      "WHEN domain_code = '" + EscapeString(identifier) + "' THEN 2 "
      "ELSE 3 END LIMIT 1";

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
      "SELECT id, domain_code, name, creator, status, payer, description, "
      "public_key, private_key, created_at, updated_at FROM domain WHERE name = '" +
      EscapeString(identifier) + "' ORDER BY created_at DESC, id DESC";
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
    *error = "安全域名称存在多条匹配，请使用安全域编码或公钥";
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
        "SELECT id, domain_code, account, auth_user_id, auth_user_name FROM visible_user "
        "WHERE domain_code = '" +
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
  domain->domain_instances = GetDomainInstances(domain_code);

  // Load export audits
  {
    std::string sql =
        "SELECT id, apply_code, apply_type, instance_code, domain_code, "
        "applicant, file_count, total_file_size, status, apply_time, reason, "
        "file_paths "
        "FROM audit WHERE domain_code = '" +
        EscapeString(domain_code) + "' ORDER BY apply_time DESC";
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        domain->export_audits.push_back(ReadExportAudit(stmt));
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
      "INSERT INTO \"instance\" (";
  if (detail.id > 0) {
    sql += "id, ";
  }
  sql +=
      "instance_code, domain_code, status, name, creator, disk_partition, "
      "created_at, volumn_id, volumn_size, auth_file, acl, extra) VALUES (";
  if (detail.id > 0) {
    sql += std::to_string(detail.id) + ", ";
  }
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
  if (detail.id <= 0) {
    sqlite3_stmt* stmt = nullptr;
    std::string id_sql =
        "SELECT id FROM \"instance\" WHERE instance_code = '" + EscapeString(detail.instance_code) +
        "' LIMIT 1";
    if (sqlite3_prepare_v2(db_, id_sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
      if (sqlite3_step(stmt) == SQLITE_ROW) {
        detail.id = sqlite3_column_int64(stmt, 0);
      }
      sqlite3_finalize(stmt);
    }
  }
  return true;
}

bool Database::UpdateDomainInstanceAuthFileAndAcl(const std::string& identifier,
                                                  const std::string& auth_file,
  const std::string& acl) {
  if (!is_open_) return false;

  auto instance = GetDomainInstance(identifier);
  if (!instance) {
    return false;
  }

  std::string sql = "UPDATE \"instance\" SET auth_file = '" + EscapeString(auth_file) +
                    "', acl = '" + EscapeString(acl) + "' WHERE instance_code = '" +
                    EscapeString(instance->instance_code) + "'";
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
      "SELECT id, instance_code, domain_code, status, name, creator, disk_partition, "
      "created_at, volumn_id, volumn_size, auth_file, acl, extra FROM \"instance\" WHERE "
      "id = '" +
      EscapeString(identifier) + "' OR instance_code = '" + EscapeString(identifier) +
      "' ORDER BY CASE WHEN id = '" + EscapeString(identifier) +
      "' THEN 1 ELSE 2 END LIMIT 1";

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
        "SELECT id, instance_code, domain_code, status, name, creator, disk_partition, "
        "created_at, volumn_id, volumn_size, auth_file, acl, extra FROM \"instance\" WHERE name = '" +
        EscapeString(identifier) + "' ORDER BY created_at DESC, id DESC";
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
      *error = "实例名称存在多条匹配，请使用实例编码";
    }
  }

  if (detail) {
    detail->export_audits = GetExportAudits(detail->instance_code, -1);
  }
  return detail;
}

std::vector<DomainInstance> Database::GetDomainInstances(const std::string& domain_code,
                                                         const std::string& status_filter) {
  std::vector<DomainInstance> instances;
  if (!is_open_) return instances;

  std::string sql =
      "SELECT id, instance_code, domain_code, status, name, creator, disk_partition, "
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

std::string Database::GetInstanceIdByVolumeId(const std::string& volume_id) {
  if (!is_open_ || volume_id.empty()) return "";

  const char* sql =
      "SELECT id FROM \"instance\" WHERE volumn_id = ? ORDER BY created_at "
      "DESC LIMIT 1";
  sqlite3_stmt* stmt = nullptr;
  if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return "";
  }

  sqlite3_bind_text(stmt, 1, volume_id.c_str(), -1, SQLITE_TRANSIENT);
  std::string instance_id;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    const char* val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    instance_id = val ? val : "";
  }
  sqlite3_finalize(stmt);
  return instance_id;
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

bool Database::UpdateInstanceStatus(const std::string& instance_id, const std::string& status) {
  if (!is_open_) return false;

  std::string sql = "UPDATE \"instance\" SET status = '" + EscapeString(status) +
                    "' WHERE id = '" + EscapeString(instance_id) + "' OR instance_code = '" +
                    EscapeString(instance_id) + "'";
  return ExecuteSql(sql);
}

bool Database::DeleteInstance(const std::string& identifier) {
  if (!is_open_) return false;

  // Get instance detail first
  auto detail = GetDomainInstance(identifier);
  if (!detail) return false;

  std::string instance_code = detail->instance_code;
  std::string sql1 =
      "DELETE FROM \"instance\" WHERE instance_code = '" + EscapeString(instance_code) + "'";
  std::string sql3 = "DELETE FROM audit WHERE instance_code = '" + EscapeString(instance_code) +
                     "'";

  return ExecuteSql(sql1) && ExecuteSql(sql3);
}

// Export request operations
bool Database::CreateExportAudit(ExportAudit& audit) {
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

  std::string sql = "INSERT INTO audit (";
  if (audit.id > 0) {
    sql += "id, ";
  }
  sql +=
      "apply_code, apply_type, instance_code, domain_code, applicant, file_count, "
      "total_file_size, status, apply_time, reason, file_paths) VALUES (";
  if (audit.id > 0) {
    sql += std::to_string(audit.id) + ", ";
  }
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
  if (audit.id <= 0) {
    sqlite3_stmt* stmt = nullptr;
    std::string id_sql =
        "SELECT id FROM audit WHERE apply_code = '" + EscapeString(audit.apply_code) + "' LIMIT 1";
    if (sqlite3_prepare_v2(db_, id_sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
      if (sqlite3_step(stmt) == SQLITE_ROW) {
        audit.id = sqlite3_column_int64(stmt, 0);
      }
      sqlite3_finalize(stmt);
    }
  }
  audit.domain_code = domain_code_val;
  audit.applicant = applicant_val;
  return true;
}

std::unique_ptr<ExportAudit> Database::GetExportAudit(const std::string& audit_id) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, domain_code, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM audit WHERE id = '" +
      EscapeString(audit_id) + "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<ExportAudit> request;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    request = std::make_unique<ExportAudit>(ReadExportAudit(stmt));
  }

  sqlite3_finalize(stmt);
  return request;
}

std::unique_ptr<ExportAudit> Database::GetExportAuditByApplyCode(const std::string& apply_code) {
  if (!is_open_ || apply_code.empty()) return nullptr;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, domain_code, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM audit WHERE apply_code = '" +
      EscapeString(apply_code) + "' ORDER BY id DESC LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<ExportAudit> request;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    request = std::make_unique<ExportAudit>(ReadExportAudit(stmt));
  }

  sqlite3_finalize(stmt);
  return request;
}

std::vector<ExportAudit> Database::GetExportAudits(const std::string& instance_code,
                                                   int apply_type) {
  std::vector<ExportAudit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, domain_code, "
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
    requests.push_back(ReadExportAudit(stmt));
  }

  sqlite3_finalize(stmt);
  return requests;
}

bool Database::UpdateExportAuditStatus(const std::string& audit_id, const std::string& status) {
  if (!is_open_) return false;

  std::string sql = "UPDATE audit SET status = '" + EscapeString(status) + "' WHERE id = '" +
                    EscapeString(audit_id) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateExportAuditApplyInfo(const std::string& audit_id,
                                          const std::string& apply_code, int apply_type) {
  if (!is_open_) return false;

  std::string sql = "UPDATE audit SET apply_code = '" + EscapeString(apply_code) +
                    "', apply_type = " + std::to_string(apply_type) + " WHERE id = '" +
                    EscapeString(audit_id) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateExportAuditFileItems(const std::string& audit_id,
                                          const std::vector<ExportFileItem>& items) {
  if (!is_open_) return false;

  std::string file_paths_json = json_helper::FileItemsToJsonArray(items);
  std::string sql = "UPDATE audit SET file_paths = '" + EscapeString(file_paths_json) +
                    "' WHERE id = '" + EscapeString(audit_id) + "'";
  return ExecuteSql(sql);
}

std::vector<ExportAudit> Database::GetPendingExportAudits(const std::string& domain_code) {
  std::vector<ExportAudit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, domain_code, "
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
    requests.push_back(ReadExportAudit(stmt));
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
      "SELECT id, recipient, message_code, content, read, created_at, extra_info "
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

std::unique_ptr<Message> Database::GetMessage(const std::string& message_id) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, recipient, message_code, content, read, created_at, extra_info "
      "FROM message WHERE id = '" +
      EscapeString(message_id) + "'";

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

std::unique_ptr<Message> Database::GetMessageByCode(const std::string& message_code) {
  if (!is_open_ || message_code.empty()) return nullptr;

  std::string sql =
      "SELECT id, recipient, message_code, content, read, created_at, extra_info "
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

bool Database::MarkMessageAsRead(const std::string& message_id) {
  if (!is_open_) return false;

  std::string sql = "UPDATE message SET read = 1 WHERE id = '" + EscapeString(message_id) + "'";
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

bool Database::DeleteMessage(const std::string& message_id) {
  if (!is_open_) return false;

  std::string sql = "DELETE FROM message WHERE id = '" + EscapeString(message_id) + "'";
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
      "SELECT i.id, i.instance_code, i.domain_code, i.status, i.name, i.creator, "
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

std::vector<ExportAudit> Database::GetPendingApplyAuditsForCreator(
    const std::string& creator_username, int apply_type) {
  std::vector<ExportAudit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT e.id, e.apply_code, e.apply_type, e.instance_code, e.domain_code, e.applicant, "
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
    requests.push_back(ReadExportAudit(stmt));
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
