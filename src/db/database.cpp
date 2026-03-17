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
bool IsNullLiteral(const std::string& value) { return value == "null"; }

std::string NormalizeNullableText(const std::string& value) {
  return IsNullLiteral(value) ? "" : value;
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
  const char* create_tables = R"(
        CREATE TABLE IF NOT EXISTS domain(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            domain_code TEXT,
            name TEXT,
            creator TEXT,
            status TEXT,
            payer TEXT,
            description TEXT,
            public_key TEXT NOT NULL UNIQUE,
            private_key TEXT,
            created_at TEXT,
            updated_at TEXT,
            version INTEGER DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS visible_user(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            public_key TEXT NOT NULL,
            account TEXT NOT NULL,
            auth_user_id TEXT,
            auth_user_name TEXT,
            version INTEGER DEFAULT 0,
            UNIQUE (public_key, account)
        );

        CREATE TABLE IF NOT EXISTS export_audit(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            apply_code TEXT,
            apply_type INTEGER,
            instance_code TEXT NOT NULL,
            public_key TEXT NOT NULL,
            applicant TEXT,
            file_count INTEGER NOT NULL,
            total_file_size INTEGER NOT NULL,
            status TEXT NOT NULL,
            apply_time TEXT NOT NULL,
            reason TEXT,
            file_paths TEXT,
            version INTEGER DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS domain_instance(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            instance_code TEXT,
            domain_pub_key TEXT,
            status TEXT,
            name TEXT,
            creator TEXT,
            disk_partition TEXT,
            created_at TEXT,
            duration TEXT,
            volumn_id TEXT,
            volumn_size INTEGER,
            auth_file TEXT,
            acl TEXT,
            extra TEXT,
            version INTEGER DEFAULT 0
        );
        
        CREATE TABLE IF NOT EXISTS users(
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
        
        CREATE TABLE IF NOT EXISTS messages(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            recipient TEXT NOT NULL,
            message_code TEXT NOT NULL,
            content TEXT NOT NULL,
            read INTEGER DEFAULT 0,
            created_at TEXT NOT NULL,
            extra_info TEXT,
            version INTEGER DEFAULT 0,
            UNIQUE(recipient, message_code)
        );

        CREATE TABLE IF NOT EXISTS sync_state(
            key TEXT PRIMARY KEY,
            value TEXT
        );
        
        CREATE TABLE IF NOT EXISTS sync_object_version(
            entity_type TEXT NOT NULL,
            entity_id TEXT NOT NULL,
            version INTEGER NOT NULL DEFAULT 0,
            updated_at TEXT,
            PRIMARY KEY (entity_type, entity_id)
        );
        
        CREATE TABLE IF NOT EXISTS sync_outbox(
            mutation_id TEXT PRIMARY KEY,
            account TEXT,
            device_id TEXT,
            entity_type TEXT,
            entity_id TEXT,
            op TEXT,
            payload TEXT,
            base_version INTEGER,
            created_at TEXT,
            status TEXT
        );
    )";

  return ExecuteSql(create_tables);
}

// User operations
bool Database::RegisterUser(const std::string& username, const std::string& password) {
  if (!is_open_) return false;

  std::string sql = "INSERT INTO users (username, password) VALUES ('" + EscapeString(username) +
                    "', '" + EscapeString(password) + "')";
  return ExecuteSql(sql);
}

std::unique_ptr<User> Database::LoginUser(const std::string& username,
                                          const std::string& password) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, username, created_at, token, refresh_token, auth_user_id, "
      "auth_user_name, phone, email, avatar, last_login_time, is_set_password "
      "FROM users WHERE username = '" +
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
      "FROM users WHERE username = '" +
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

  std::string sql = "SELECT id FROM users WHERE LOWER(username) = LOWER('" +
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
      "UPDATE users SET token = '" + EscapeString(token) + "', refresh_token = '" +
      EscapeString(refresh_token) +
      "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE id = " + std::to_string(user_id);
  return ExecuteSql(sql);
}

bool Database::UpdateUserInfo(int user_id, const User& user) {
  if (!is_open_ || user_id <= 0) return false;

  std::string sql =
      "UPDATE users SET auth_user_id = '" + EscapeString(user.auth_user_id) +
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
      "ON CONFLICT(public_key) DO UPDATE SET "
      "domain_code=excluded.domain_code, "
      "name=excluded.name, "
      "creator=excluded.creator, "
      "status=excluded.status, "
      "payer=excluded.payer, "
      "description=excluded.description, "
      "private_key=excluded.private_key, "
      "created_at=excluded.created_at, "
      "updated_at=excluded.updated_at";

  bool ok = ExecuteSql(sql);
  if (!ok) {
    return false;
  }

  // Keep existing visible_user rows and update by unique key (public_key,
  // account) so row ids remain stable across repeated domain sync/list
  // operations.
  for (const auto& vu : domain.visible_users) {
    if (vu.account.empty()) {
      continue;
    }
    std::string ins_vu =
        "INSERT INTO visible_user (public_key, account, auth_user_id, "
        "auth_user_name) VALUES ('" +
        EscapeString(domain.public_key) + "', '" + EscapeString(vu.account) + "', '" +
        EscapeString(vu.auth_user_id) + "', '" + EscapeString(vu.auth_user_name) +
        "') "
        "ON CONFLICT(public_key, account) DO UPDATE SET "
        "auth_user_id=excluded.auth_user_id, "
        "auth_user_name=excluded.auth_user_name";
    ExecuteSql(ins_vu);
  }

  return true;
}

bool Database::UpdateDomain(const std::string& identifier, const Domain& domain) {
  if (!is_open_) return false;

  auto existing = FindDomainByIdentifier(identifier);
  if (!existing || existing->public_key.empty()) {
    return false;
  }

  std::string sql = "UPDATE domain SET domain_code = '" + EscapeString(domain.domain_code) +
                    "', name = '" + EscapeString(domain.name) + "', creator = '" +
                    EscapeString(domain.creator) + "', status = '" + EscapeString(domain.status) +
                    "', payer = '" + EscapeString(domain.payer) + "', description = '" +
                    EscapeString(domain.description) + "', private_key = '" +
                    EscapeString(domain.private_key) +
                    "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE "
                    "public_key = '" +
                    EscapeString(existing->public_key) + "'";

  bool ok = ExecuteSql(sql);
  if (!ok) {
    return false;
  }

  std::string del_vu =
      "DELETE FROM visible_user WHERE public_key = '" + EscapeString(existing->public_key) + "'";
  ExecuteSql(del_vu);

  for (const auto& vu : domain.visible_users) {
    if (vu.account.empty()) {
      continue;
    }
    std::string ins_vu =
        "INSERT OR REPLACE INTO visible_user (public_key, account, "
        "auth_user_id, auth_user_name) VALUES ('" +
        EscapeString(existing->public_key) + "', '" + EscapeString(vu.account) + "', '" +
        EscapeString(vu.auth_user_id) + "', '" + EscapeString(vu.auth_user_name) + "')";
    ExecuteSql(ins_vu);
  }

  return true;
}

bool Database::RemoveDomain(const std::string& identifier) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->public_key.empty()) {
    return false;
  }

  std::string pub_key = domain->public_key;

  std::string sql_vu =
      "DELETE FROM visible_user WHERE public_key = '" + EscapeString(pub_key) + "'";
  std::string sql_ea =
      "DELETE FROM export_audit WHERE public_key = '" + EscapeString(pub_key) + "'";

  std::string sql_di =
      "DELETE FROM domain_instance WHERE domain_pub_key = '" + EscapeString(pub_key) + "'";
  std::string sql_domain = "DELETE FROM domain WHERE public_key = '" + EscapeString(pub_key) + "'";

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
    Domain domain;
    domain.id = sqlite3_column_int64(stmt, 0);
    const char* domain_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    domain.domain_code = domain_code ? domain_code : "";
    const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    domain.name = name ? name : "";
    const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    domain.creator = creator ? creator : "";
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    domain.status = status ? status : "";
    const char* payer = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    domain.payer = payer ? payer : "";
    const char* description = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    domain.description = description ? description : "";
    const char* pub_key = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    domain.public_key = pub_key ? pub_key : "";
    const char* private_key = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    domain.private_key = private_key ? private_key : "";
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    domain.created_at = created_at ? created_at : "";
    const char* updated_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    domain.updated_at = updated_at ? updated_at : "";

    if (!domain.public_key.empty()) {
      std::string vu_sql =
          "SELECT id, account, auth_user_id, auth_user_name FROM visible_user "
          "WHERE public_key = '" +
          EscapeString(domain.public_key) + "'";
      sqlite3_stmt* vu_stmt;
      if (sqlite3_prepare_v2(db_, vu_sql.c_str(), -1, &vu_stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(vu_stmt) == SQLITE_ROW) {
          const char* acc = reinterpret_cast<const char*>(sqlite3_column_text(vu_stmt, 1));
          const char* auth_user_id = reinterpret_cast<const char*>(sqlite3_column_text(vu_stmt, 2));
          const char* auth_user_name =
              reinterpret_cast<const char*>(sqlite3_column_text(vu_stmt, 3));
          if (acc) {
            VisibleUser u;
            u.id = sqlite3_column_int64(vu_stmt, 0);
            u.public_key = domain.public_key;
            u.account = acc;
            u.auth_user_id = auth_user_id ? auth_user_id : "";
            u.auth_user_name = auth_user_name ? auth_user_name : "";
            domain.visible_users.push_back(u);
          }
        }
        sqlite3_finalize(vu_stmt);
      }
    }

    domains.push_back(domain);
  }

  sqlite3_finalize(stmt);
  return domains;
}

std::unique_ptr<Domain> Database::FindDomainByIdentifier(const std::string& identifier) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, domain_code, name, creator, status, payer, description, "
      "public_key, private_key, created_at, updated_at FROM domain "
      "WHERE public_key = '" +
      EscapeString(identifier) + "' OR domain_code = '" + EscapeString(identifier) + "' OR id = '" +
      EscapeString(identifier) + "' OR name = '" + EscapeString(identifier) + "' LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<Domain> domain;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    domain = std::make_unique<Domain>();
    domain->id = sqlite3_column_int64(stmt, 0);
    const char* domain_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    domain->domain_code = domain_code ? domain_code : "";
    const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    domain->name = name ? name : "";
    const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    domain->creator = creator ? creator : "";
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    domain->status = status ? status : "";
    const char* payer = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    domain->payer = payer ? payer : "";
    const char* description = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    domain->description = description ? description : "";
    const char* pub_key = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    domain->public_key = pub_key ? pub_key : "";
    const char* private_key = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    domain->private_key = private_key ? private_key : "";
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    domain->created_at = created_at ? created_at : "";
    const char* updated_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    domain->updated_at = updated_at ? updated_at : "";
  }

  sqlite3_finalize(stmt);
  return domain;
}

std::unique_ptr<Domain> Database::GetDomain(const std::string& identifier) {
  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->public_key.empty()) {
    return nullptr;
  }

  std::string pub_key = domain->public_key;

  // Load visible users
  {
    std::string vu_sql =
        "SELECT id, account, auth_user_id, auth_user_name FROM visible_user "
        "WHERE public_key = '" +
        EscapeString(pub_key) + "'";
    sqlite3_stmt* vu_stmt;
    if (sqlite3_prepare_v2(db_, vu_sql.c_str(), -1, &vu_stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(vu_stmt) == SQLITE_ROW) {
        const char* acc = reinterpret_cast<const char*>(sqlite3_column_text(vu_stmt, 1));
        const char* auth_user_id = reinterpret_cast<const char*>(sqlite3_column_text(vu_stmt, 2));
        const char* auth_user_name = reinterpret_cast<const char*>(sqlite3_column_text(vu_stmt, 3));
        if (acc) {
          VisibleUser u;
          u.id = sqlite3_column_int64(vu_stmt, 0);
          u.public_key = pub_key;
          u.account = acc;
          u.auth_user_id = auth_user_id ? auth_user_id : "";
          u.auth_user_name = auth_user_name ? auth_user_name : "";
          domain->visible_users.push_back(u);
        }
      }
      sqlite3_finalize(vu_stmt);
    }
  }

  // Load instances
  domain->domain_instances = GetDomainInstances(pub_key);

  // Load export audits
  {
    std::string sql =
        "SELECT id, apply_code, apply_type, instance_code, public_key, "
        "applicant, file_count, total_file_size, status, apply_time, reason, "
        "file_paths "
        "FROM export_audit WHERE public_key = '" +
        EscapeString(pub_key) + "' ORDER BY apply_time DESC";
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        ExportAudit audit;
        audit.id = sqlite3_column_int64(stmt, 0);
        const char* apply_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        audit.apply_code = apply_code ? apply_code : "";
        audit.apply_type = sqlite3_column_int(stmt, 2);
        const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        audit.instance_code = instance_code ? instance_code : "";
        const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        audit.public_key = pk ? pk : "";
        const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        audit.applicant = applicant ? applicant : "";
        audit.file_count = sqlite3_column_int(stmt, 6);
        audit.total_file_size = sqlite3_column_int64(stmt, 7);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        audit.status = status ? status : "";
        const char* apply_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        audit.apply_time = apply_time ? apply_time : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        audit.reason = reason ? reason : "";
        const char* file_paths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        if (file_paths) {
          audit.file_items = json_helper::JsonArrayToFileItems(file_paths);
        }
        domain->export_audits.push_back(audit);
      }
      sqlite3_finalize(stmt);
    }
  }

  return domain;
}

bool Database::UpdateDomainStatus(const std::string& identifier, const std::string& status) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->public_key.empty()) {
    return false;
  }

  std::string sql = "UPDATE domain SET status = '" + EscapeString(status) +
                    "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE "
                    "public_key = '" +
                    EscapeString(domain->public_key) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateDomainStatusAndDescription(const std::string& identifier,
                                                const std::string& status,
                                                const std::string& description) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->public_key.empty()) {
    return false;
  }

  std::string sql = "UPDATE domain SET status = '" + EscapeString(status) + "', description = '" +
                    EscapeString(description) +
                    "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE "
                    "public_key = '" +
                    EscapeString(domain->public_key) + "'";
  return ExecuteSql(sql);
}

// Instance operations
bool Database::SaveDomainInstance(DomainInstance& detail) {
  if (!is_open_) return false;

  std::string extra_json = detail.extra;
  std::string sql;
  if (detail.id > 0) {
    sql =
        "INSERT OR REPLACE INTO domain_instance "
        "(id, instance_code, domain_pub_key, status, name, creator, "
        "disk_partition, created_at, duration, "
        "volumn_id, volumn_size, auth_file, acl, extra) VALUES (" +
        std::to_string(detail.id) + ", '" + EscapeString(detail.instance_code) + "', '" +
        EscapeString(detail.domain_public_key) + "', '" + EscapeString(detail.status) + "', '" +
        EscapeString(detail.name) + "', '" + EscapeString(detail.creator) + "', '" +
        EscapeString(detail.disk_partition) + "', '" + EscapeString(detail.created_at) + "', '" +
        EscapeString(detail.duration) + "', '" + EscapeString(detail.volume_id) + "', " +
        std::to_string(detail.volume_size) + ", '" + EscapeString(detail.auth_file) + "', '" +
        EscapeString(detail.acl) + "', '" + EscapeString(extra_json) + "')";
  } else {
    sql =
        "INSERT INTO domain_instance "
        "(instance_code, domain_pub_key, status, name, creator, "
        "disk_partition, created_at, duration, "
        "volumn_id, volumn_size, auth_file, acl, extra) VALUES ('" +
        EscapeString(detail.instance_code) + "', '" + EscapeString(detail.domain_public_key) +
        "', '" + EscapeString(detail.status) + "', '" + EscapeString(detail.name) + "', '" +
        EscapeString(detail.creator) + "', '" + EscapeString(detail.disk_partition) + "', '" +
        EscapeString(detail.created_at) + "', '" + EscapeString(detail.duration) + "', '" +
        EscapeString(detail.volume_id) + "', " + std::to_string(detail.volume_size) + ", '" +
        EscapeString(detail.auth_file) + "', '" + EscapeString(detail.acl) + "', '" +
        EscapeString(extra_json) + "')";
  }

  bool ok = ExecuteSql(sql);
  if (!ok) {
    return false;
  }
  if (detail.id <= 0) {
    detail.id = sqlite3_last_insert_rowid(db_);
  }
  return true;
}

bool Database::UpdateDomainInstanceAuthFileAndAcl(const std::string& identifier,
                                                  const std::string& auth_file,
                                                  const std::string& acl) {
  if (!is_open_) return false;

  std::string sql = "UPDATE domain_instance SET auth_file = '" + EscapeString(auth_file) +
                    "', acl = '" + EscapeString(acl) + "' WHERE id = '" + EscapeString(identifier) +
                    "' OR instance_code = '" + EscapeString(identifier) + "' OR name = '" +
                    EscapeString(identifier) + "'";
  return ExecuteSql(sql);
}

std::unique_ptr<DomainInstance> Database::GetDomainInstance(const std::string& identifier) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, instance_code, domain_pub_key, status, name, creator, "
      "disk_partition, created_at, "
      "duration, volumn_id, volumn_size, auth_file, acl, extra FROM "
      "domain_instance "
      "WHERE id = '" +
      EscapeString(identifier) + "' OR instance_code = '" + EscapeString(identifier) +
      "' OR name = '" + EscapeString(identifier) + "' ORDER BY created_at DESC LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<DomainInstance> detail;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    detail = std::make_unique<DomainInstance>();
    detail->id = sqlite3_column_int64(stmt, 0);
    const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    detail->instance_code = instance_code ? instance_code : "";
    const char* pub_key = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    detail->domain_public_key = pub_key ? pub_key : "";
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    detail->status = status ? status : "";
    const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    detail->name = name ? name : "";
    const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    detail->creator = creator ? creator : "";
    const char* disk_partition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    detail->disk_partition = disk_partition ? disk_partition : "";
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    detail->created_at = created_at ? created_at : "";
    const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    detail->duration = duration ? duration : "";
    const char* volumn_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    detail->volume_id = volumn_id ? volumn_id : "";
    detail->volume_size = sqlite3_column_int64(stmt, 10);
    const char* auth_file = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
    detail->auth_file = auth_file ? auth_file : "";
    const char* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 12));
    detail->acl = acl ? acl : "";
    const char* extra = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 13));
    detail->extra = extra ? extra : "";

    detail->whitelist.clear();
    if (!detail->acl.empty()) {
      auto items = json_helper::ParseJsonArray(detail->acl);
      for (const auto& item : items) {
        auto it = item.find("file_path");
        if (it != item.end() && !it->second.empty()) {
          detail->whitelist.push_back(it->second);
        }
      }
    }

    detail->export_audits = GetExportAudits(
        detail->instance_code.empty() ? std::to_string(detail->id) : detail->instance_code);
  }

  sqlite3_finalize(stmt);
  return detail;
}

std::vector<DomainInstance> Database::GetDomainInstances(const std::string& domain_pub_key,
                                                         const std::string& status_filter) {
  std::vector<DomainInstance> instances;
  if (!is_open_) return instances;

  std::string sql =
      "SELECT id, instance_code, domain_pub_key, status, name, creator, "
      "disk_partition, created_at, "
      "duration, volumn_id, volumn_size, auth_file, acl, extra FROM "
      "domain_instance";

  std::vector<std::string> conditions;
  if (!domain_pub_key.empty()) {
    conditions.push_back("domain_pub_key = '" + EscapeString(domain_pub_key) + "'");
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
    DomainInstance detail;
    detail.id = sqlite3_column_int64(stmt, 0);
    const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    detail.instance_code = instance_code ? instance_code : "";
    const char* pub_key = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    detail.domain_public_key = pub_key ? pub_key : "";
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    detail.status = status ? status : "";
    const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    detail.name = name ? name : "";
    const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    detail.creator = creator ? creator : "";
    const char* disk_partition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    detail.disk_partition = disk_partition ? disk_partition : "";
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    detail.created_at = created_at ? created_at : "";
    const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    detail.duration = duration ? duration : "";
    const char* volumn_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    detail.volume_id = volumn_id ? volumn_id : "";
    detail.volume_size = sqlite3_column_int64(stmt, 10);
    const char* auth_file = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
    detail.auth_file = auth_file ? auth_file : "";
    const char* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 12));
    detail.acl = acl ? acl : "";
    const char* extra = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 13));
    detail.extra = extra ? extra : "";

    detail.whitelist.clear();
    if (!detail.acl.empty()) {
      auto items = json_helper::ParseJsonArray(detail.acl);
      for (const auto& item : items) {
        auto it = item.find("file_path");
        if (it != item.end() && !it->second.empty()) {
          detail.whitelist.push_back(it->second);
        }
      }
    }

    instances.push_back(detail);
  }

  sqlite3_finalize(stmt);
  return instances;
}

bool Database::IsVolumeIdUsed(const std::string& volume_id, bool* query_ok) {
  if (query_ok) *query_ok = false;
  if (!is_open_ || volume_id.empty()) return false;

  const char* sql = "SELECT 1 FROM domain_instance WHERE volumn_id = ? LIMIT 1";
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
      "SELECT id FROM domain_instance WHERE volumn_id = ? ORDER BY created_at "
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
      "SELECT disk_partition FROM domain_instance WHERE volumn_id = ? ORDER BY "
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

  std::string sql = "UPDATE domain_instance SET status = '" + EscapeString(status) +
                    "' WHERE id = '" + EscapeString(instance_id) + "' OR name = '" +
                    EscapeString(instance_id) + "'";
  return ExecuteSql(sql);
}

bool Database::DeleteInstance(const std::string& identifier) {
  if (!is_open_) return false;

  // Get instance detail first
  auto detail = GetDomainInstance(identifier);
  if (!detail) return false;

  std::string instance_id = std::to_string(detail->id);
  std::string instance_code = detail->instance_code.empty() ? instance_id : detail->instance_code;
  std::string sql1 = "DELETE FROM domain_instance WHERE id = '" + EscapeString(instance_id) + "'";
  std::string sql3 =
      "DELETE FROM export_audit WHERE instance_code = '" + EscapeString(instance_code) + "'";

  return ExecuteSql(sql1) && ExecuteSql(sql3);
}

// Export request operations
bool Database::CreateExportAudit(ExportAudit& audit) {
  if (!is_open_) return false;

  std::string public_key_val = audit.public_key;
  std::string applicant_val = audit.applicant;
  if (public_key_val.empty() || applicant_val.empty()) {
    auto instance = GetDomainInstance(audit.instance_code);
    if (!instance || instance->domain_public_key.empty()) {
      return false;
    }
    if (public_key_val.empty()) {
      public_key_val = instance->domain_public_key;
    }
    if (applicant_val.empty()) {
      applicant_val = instance->creator;
    }
  }

  std::string file_paths_json = json_helper::FileItemsToJsonArray(audit.file_items);
  std::string reason_value = NormalizeNullableText(audit.reason);

  std::string sql;
  if (audit.id > 0) {
    sql =
        "INSERT OR REPLACE INTO export_audit (id, apply_code, apply_type, "
        "instance_code, public_key, applicant, file_count, total_file_size, "
        "status, "
        "apply_time, reason, file_paths) VALUES (" +
        std::to_string(audit.id) + ", '" + EscapeString(audit.apply_code) + "', " +
        std::to_string(audit.apply_type) + ", '" + EscapeString(audit.instance_code) + "', '" +
        EscapeString(public_key_val) + "', '" + EscapeString(applicant_val) + "', " +
        std::to_string(audit.file_count) + ", " + std::to_string(audit.total_file_size) + ", '" +
        EscapeString(audit.status) + "', '" + EscapeString(audit.apply_time) + "', '" +
        EscapeString(reason_value) + "', '" + EscapeString(file_paths_json) + "')";
  } else {
    sql =
        "INSERT INTO export_audit (apply_code, apply_type, instance_code, "
        "public_key, applicant, file_count, total_file_size, status, "
        "apply_time, reason, file_paths) VALUES ('" +
        EscapeString(audit.apply_code) + "', " + std::to_string(audit.apply_type) + ", '" +
        EscapeString(audit.instance_code) + "', '" + EscapeString(public_key_val) + "', '" +
        EscapeString(applicant_val) + "', " + std::to_string(audit.file_count) + ", " +
        std::to_string(audit.total_file_size) + ", '" + EscapeString(audit.status) + "', '" +
        EscapeString(audit.apply_time) + "', '" + EscapeString(reason_value) + "', '" +
        EscapeString(file_paths_json) + "')";
  }
  bool ok = ExecuteSql(sql);
  if (!ok) {
    return false;
  }
  if (audit.id <= 0) {
    audit.id = sqlite3_last_insert_rowid(db_);
  }
  return true;
}

std::unique_ptr<ExportAudit> Database::GetExportAudit(const std::string& audit_id) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, public_key, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM export_audit WHERE id = '" +
      EscapeString(audit_id) + "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<ExportAudit> request;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    request = std::make_unique<ExportAudit>();
    request->id = sqlite3_column_int64(stmt, 0);
    const char* apply_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    request->apply_code = apply_code ? apply_code : "";
    request->apply_type = sqlite3_column_int(stmt, 2);
    const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    request->instance_code = instance_code ? instance_code : "";
    const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    request->public_key = pk ? pk : "";
    const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    request->applicant = applicant ? applicant : "";
    request->file_count = sqlite3_column_int(stmt, 6);
    request->total_file_size = sqlite3_column_int64(stmt, 7);
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    request->status = status ? status : "";
    const char* apply_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    request->apply_time = apply_time ? apply_time : "";
    const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    request->reason = reason ? reason : "";
    const char* file_paths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
    if (file_paths) {
      request->file_items = json_helper::JsonArrayToFileItems(file_paths);
    }
  }

  sqlite3_finalize(stmt);
  return request;
}

std::unique_ptr<ExportAudit> Database::GetExportAuditByApplyCode(const std::string& apply_code) {
  if (!is_open_ || apply_code.empty()) return nullptr;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, public_key, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM export_audit WHERE apply_code = '" +
      EscapeString(apply_code) + "' ORDER BY id DESC LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<ExportAudit> request;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    request = std::make_unique<ExportAudit>();
    request->id = sqlite3_column_int64(stmt, 0);
    const char* apply_code_text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    request->apply_code = apply_code_text ? apply_code_text : "";
    request->apply_type = sqlite3_column_int(stmt, 2);
    const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    request->instance_code = instance_code ? instance_code : "";
    const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    request->public_key = pk ? pk : "";
    const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    request->applicant = applicant ? applicant : "";
    request->file_count = sqlite3_column_int(stmt, 6);
    request->total_file_size = sqlite3_column_int64(stmt, 7);
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    request->status = status ? status : "";
    const char* apply_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    request->apply_time = apply_time ? apply_time : "";
    const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    request->reason = reason ? reason : "";
    const char* file_paths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
    if (file_paths) {
      request->file_items = json_helper::JsonArrayToFileItems(file_paths);
    }
  }

  sqlite3_finalize(stmt);
  return request;
}

std::vector<ExportAudit> Database::GetExportAudits(const std::string& instance_code,
                                                   int apply_type) {
  std::vector<ExportAudit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, public_key, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM export_audit";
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
    ExportAudit request;
    request.id = sqlite3_column_int64(stmt, 0);
    const char* apply_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    request.apply_code = apply_code ? apply_code : "";
    request.apply_type = sqlite3_column_int(stmt, 2);
    const char* instance_code_val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    request.instance_code = instance_code_val ? instance_code_val : "";
    const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    request.public_key = pk ? pk : "";
    const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    request.applicant = applicant ? applicant : "";
    request.file_count = sqlite3_column_int(stmt, 6);
    request.total_file_size = sqlite3_column_int64(stmt, 7);
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    request.status = status ? status : "";
    const char* apply_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    request.apply_time = apply_time ? apply_time : "";
    const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    request.reason = reason ? reason : "";
    const char* file_paths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
    if (file_paths) {
      request.file_items = json_helper::JsonArrayToFileItems(file_paths);
    }
    requests.push_back(request);
  }

  sqlite3_finalize(stmt);
  return requests;
}

bool Database::UpdateExportAuditStatus(const std::string& audit_id, const std::string& status) {
  if (!is_open_) return false;

  std::string sql = "UPDATE export_audit SET status = '" + EscapeString(status) + "' WHERE id = '" +
                    EscapeString(audit_id) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateExportAuditApplyInfo(const std::string& audit_id,
                                          const std::string& apply_code, int apply_type) {
  if (!is_open_) return false;

  std::string sql = "UPDATE export_audit SET apply_code = '" + EscapeString(apply_code) +
                    "', apply_type = " + std::to_string(apply_type) + " WHERE id = '" +
                    EscapeString(audit_id) + "'";
  return ExecuteSql(sql);
}

bool Database::UpdateExportAuditFileItems(const std::string& audit_id,
                                          const std::vector<ExportFileItem>& items) {
  if (!is_open_) return false;

  std::string file_paths_json = json_helper::FileItemsToJsonArray(items);
  std::string sql = "UPDATE export_audit SET file_paths = '" + EscapeString(file_paths_json) +
                    "' WHERE id = '" + EscapeString(audit_id) + "'";
  return ExecuteSql(sql);
}

std::vector<ExportAudit> Database::GetPendingExportAudits(const std::string& domain_pub_key) {
  std::vector<ExportAudit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT id, apply_code, apply_type, instance_code, public_key, "
      "applicant, file_count, total_file_size, status, apply_time, reason, "
      "file_paths "
      "FROM export_audit WHERE status = '待审核'";
  if (!domain_pub_key.empty()) {
    sql += " AND public_key = '" + EscapeString(domain_pub_key) + "'";
  }
  sql += " ORDER BY apply_time DESC";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return requests;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    ExportAudit request;
    request.id = sqlite3_column_int64(stmt, 0);
    const char* apply_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    request.apply_code = apply_code ? apply_code : "";
    request.apply_type = sqlite3_column_int(stmt, 2);
    const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    request.instance_code = instance_code ? instance_code : "";
    const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    request.public_key = pk ? pk : "";
    const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    request.applicant = applicant ? applicant : "";
    request.file_count = sqlite3_column_int(stmt, 6);
    request.total_file_size = sqlite3_column_int64(stmt, 7);
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    request.status = status ? status : "";
    const char* apply_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    request.apply_time = apply_time ? apply_time : "";
    const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    request.reason = reason ? reason : "";
    const char* file_paths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
    if (file_paths) {
      request.file_items = json_helper::JsonArrayToFileItems(file_paths);
    }
    requests.push_back(request);
  }

  sqlite3_finalize(stmt);
  return requests;
}

// Message operations
bool Database::AddMessage(const Message& message) {
  if (!is_open_) return false;

  if (message.recipient.empty() || message.message_code.empty()) {
    return false;
  }

  std::string sql =
      "INSERT INTO messages (recipient, message_code, content, read, "
      "created_at, extra_info) VALUES ('" +
      EscapeString(message.recipient) + "', '" + EscapeString(message.message_code) + "', '" +
      EscapeString(message.content) + "', " + (message.read ? "1" : "0") + ", '" +
      EscapeString(message.created_at) + "', '" + EscapeString(message.extra_info) +
      "') "
      "ON CONFLICT(recipient, message_code) DO UPDATE SET "
      "content=excluded.content, "
      "read=excluded.read, "
      "created_at=excluded.created_at, "
      "extra_info=excluded.extra_info";
  return ExecuteSql(sql);
}

std::vector<Message> Database::GetMessages(const std::string& recipient,
                                           const std::string& filter) {
  std::vector<Message> messages;
  if (!is_open_) return messages;

  std::string sql =
      "SELECT id, recipient, message_code, content, read, created_at, "
      "extra_info FROM messages WHERE "
      "recipient = '" +
      EscapeString(recipient) + "'";
  if (filter == "unread") {
    sql += " AND read = 0";
  }
  sql += " ORDER BY created_at DESC";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return messages;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    Message msg;
    msg.id = sqlite3_column_int64(stmt, 0);
    const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    msg.recipient = recip ? recip : "";
    const char* message_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    msg.message_code = message_code ? message_code : "";
    const char* content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    msg.content = content ? content : "";
    msg.read = sqlite3_column_int(stmt, 4) == 1;
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    msg.created_at = created_at ? created_at : "";
    const char* extra_info = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    msg.extra_info = extra_info ? extra_info : "";
    messages.push_back(msg);
  }

  sqlite3_finalize(stmt);
  return messages;
}

std::unique_ptr<Message> Database::GetMessage(const std::string& message_id) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, recipient, message_code, content, read, created_at, "
      "extra_info FROM messages WHERE id = '" +
      EscapeString(message_id) + "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<Message> msg;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    msg = std::make_unique<Message>();
    msg->id = sqlite3_column_int64(stmt, 0);
    const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    msg->recipient = recip ? recip : "";
    const char* message_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    msg->message_code = message_code ? message_code : "";
    const char* content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    msg->content = content ? content : "";
    msg->read = sqlite3_column_int(stmt, 4) == 1;
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    msg->created_at = created_at ? created_at : "";
    const char* extra_info = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    msg->extra_info = extra_info ? extra_info : "";
  }

  sqlite3_finalize(stmt);
  return msg;
}

std::unique_ptr<Message> Database::GetMessageByCode(const std::string& recipient,
                                                    const std::string& message_code) {
  if (!is_open_) return nullptr;

  std::string sql =
      "SELECT id, recipient, message_code, content, read, created_at, "
      "extra_info FROM messages WHERE "
      "recipient = '" +
      EscapeString(recipient) + "' AND message_code = '" + EscapeString(message_code) + "' LIMIT 1";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return nullptr;
  }

  std::unique_ptr<Message> msg;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    msg = std::make_unique<Message>();
    msg->id = sqlite3_column_int64(stmt, 0);
    const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    msg->recipient = recip ? recip : "";
    const char* code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    msg->message_code = code ? code : "";
    const char* content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    msg->content = content ? content : "";
    msg->read = sqlite3_column_int(stmt, 4) == 1;
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    msg->created_at = created_at ? created_at : "";
    const char* extra_info = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    msg->extra_info = extra_info ? extra_info : "";
  }

  sqlite3_finalize(stmt);
  return msg;
}

bool Database::MarkMessageAsRead(const std::string& message_id) {
  if (!is_open_) return false;

  std::string sql = "UPDATE messages SET read = 1 WHERE id = '" + EscapeString(message_id) + "'";
  return ExecuteSql(sql);
}

int Database::MarkAllMessagesAsRead(const std::string& recipient) {
  if (!is_open_) return 0;

  // Get count first
  std::string count_sql =
      "SELECT COUNT(*) FROM messages WHERE read = 0 AND "
      "recipient = '" +
      EscapeString(recipient) + "'";

  sqlite3_stmt* stmt;
  int count = 0;
  if (sqlite3_prepare_v2(db_, count_sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      count = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
  }

  std::string sql =
      "UPDATE messages SET read = 1 WHERE "
      "recipient = '" +
      EscapeString(recipient) + "'";
  ExecuteSql(sql);

  return count;
}

bool Database::DeleteMessage(const std::string& message_id) {
  if (!is_open_) return false;

  std::string sql = "DELETE FROM messages WHERE id = '" + EscapeString(message_id) + "'";
  return ExecuteSql(sql);
}

int Database::GetUnreadCount(const std::string& recipient) {
  if (!is_open_) return 0;

  std::string sql =
      "SELECT COUNT(*) FROM messages WHERE read = 0 AND "
      "recipient = '" +
      EscapeString(recipient) + "'";

  sqlite3_stmt* stmt;
  int count = 0;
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
      "SELECT i.id, i.instance_code, i.domain_pub_key, i.status, i.name, "
      "i.creator, i.disk_partition, "
      "i.created_at, i.duration, i.volumn_id, i.volumn_size FROM "
      "domain_instance i "
      "JOIN domain d ON i.domain_pub_key = d.public_key "
      "WHERE i.status = '待审核' AND d.creator = '" +
      EscapeString(creator_username) + "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return instances;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    DomainInstance inst;
    inst.id = sqlite3_column_int64(stmt, 0);
    const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    inst.instance_code = instance_code ? instance_code : "";
    const char* pub_key = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    inst.domain_public_key = pub_key ? pub_key : "";
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    inst.status = status ? status : "";
    const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    inst.name = name ? name : "";
    const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    inst.creator = creator ? creator : "";
    const char* disk_partition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    inst.disk_partition = disk_partition ? disk_partition : "";
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
    inst.created_at = created_at ? created_at : "";
    const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    inst.duration = duration ? duration : "";
    instances.push_back(inst);
  }

  sqlite3_finalize(stmt);
  return instances;
}

std::vector<ExportAudit> Database::GetPendingApplyAuditsForCreator(
    const std::string& creator_username, int apply_type) {
  std::vector<ExportAudit> requests;
  if (!is_open_) return requests;

  std::string sql =
      "SELECT e.id, e.apply_code, e.apply_type, e.instance_code, e.public_key, "
      "e.applicant, e.file_count, e.total_file_size, e.status, e.apply_time, "
      "e.reason, e.file_paths "
      "FROM export_audit e JOIN domain d ON e.public_key = d.public_key "
      "WHERE e.status = '待审核' AND d.creator = '" +
      EscapeString(creator_username) + "'";
  if (apply_type >= 0) {
    sql += " AND e.apply_type = " + std::to_string(apply_type);
  }
  sql += " ORDER BY e.apply_time DESC";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return requests;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    ExportAudit audit;
    const char* id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    audit.id = sqlite3_column_int64(stmt, 0);
    const char* apply_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    audit.apply_code = apply_code ? apply_code : "";
    audit.apply_type = sqlite3_column_int(stmt, 2);
    const char* instance_code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    audit.instance_code = instance_code ? instance_code : "";
    const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    audit.public_key = pk ? pk : "";
    const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    audit.applicant = applicant ? applicant : "";
    audit.file_count = sqlite3_column_int(stmt, 6);
    audit.total_file_size = sqlite3_column_int64(stmt, 7);
    const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    audit.status = status ? status : "";
    const char* apply_time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    audit.apply_time = apply_time ? apply_time : "";
    const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
    audit.reason = reason ? reason : "";
    const char* file_paths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
    if (file_paths) {
      audit.file_items = json_helper::JsonArrayToFileItems(file_paths);
    }
    requests.push_back(audit);
  }

  sqlite3_finalize(stmt);
  return requests;
}

// Sync state operations
std::string Database::GetSyncState(const std::string& key) {
  if (!is_open_ || key.empty()) return "";

  std::string sql = "SELECT value FROM sync_state WHERE key = '" + EscapeString(key) + "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return "";
  }

  std::string value;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    const char* val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    value = val ? val : "";
  }

  sqlite3_finalize(stmt);
  return value;
}

bool Database::SetSyncState(const std::string& key, const std::string& value) {
  if (!is_open_ || key.empty()) return false;

  std::string sql = "INSERT OR REPLACE INTO sync_state (key, value) VALUES ('" + EscapeString(key) +
                    "', '" + EscapeString(value) + "')";
  return ExecuteSql(sql);
}

std::string Database::GetDeviceId() {
  std::string stored = GetSyncState("device_id");
  if (!stored.empty()) {
    return stored;
  }

  // Generate new device ID
  auto now = std::chrono::system_clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
  std::string id = "DEV_" + std::to_string(ms) + "_" + std::to_string(rand() % 1000000);
  SetSyncState("device_id", id);
  return id;
}

int64_t Database::GetLastSyncSeq(const std::string& account) {
  if (account.empty()) return 0;
  std::string key = "last_seq_" + account;
  std::string val = GetSyncState(key);
  if (val.empty()) return 0;
  try {
    return std::stoll(val);
  } catch (...) {
    return 0;
  }
}

bool Database::SetLastSyncSeq(const std::string& account, int64_t seq) {
  if (account.empty()) return false;
  std::string key = "last_seq_" + account;
  return SetSyncState(key, std::to_string(seq));
}

// Object version operations
int64_t Database::GetObjectVersion(const std::string& entity_type, const std::string& entity_id) {
  if (!is_open_ || entity_type.empty() || entity_id.empty()) return 0;

  std::string sql = "SELECT version FROM sync_object_version WHERE entity_type = '" +
                    EscapeString(entity_type) + "' AND entity_id = '" + EscapeString(entity_id) +
                    "'";

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return 0;
  }

  int64_t version = 0;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    version = sqlite3_column_int64(stmt, 0);
  }

  sqlite3_finalize(stmt);
  return version;
}

bool Database::SetObjectVersion(const std::string& entity_type, const std::string& entity_id,
                                int64_t version) {
  if (!is_open_ || entity_type.empty() || entity_id.empty()) return false;

  std::string sql =
      "INSERT OR REPLACE INTO sync_object_version (entity_type, entity_id, "
      "version, updated_at) VALUES ('" +
      EscapeString(entity_type) + "', '" + EscapeString(entity_id) + "', " +
      std::to_string(version) + ", strftime('%Y-%m-%d %H:%M:%f','now'))";
  return ExecuteSql(sql);
}

// Outbox operations
std::string Database::EnqueueMutation(const std::string& account, const std::string& entity_type,
                                      const std::string& entity_id, const std::string& op,
                                      const std::string& payload) {
  if (!is_open_ || account.empty() || entity_type.empty() || entity_id.empty()) {
    return "";
  }

  // Generate mutation ID
  auto now = std::chrono::system_clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
  std::string mutation_id = "m_" + std::to_string(ms) + "_" + std::to_string(rand() % 100000000);

  std::string device_id = GetDeviceId();
  int64_t base_version = GetObjectVersion(entity_type, entity_id);
  int64_t next_version = base_version + 1;

  // Update local object version
  if (op == "delete") {
    SetObjectVersion(entity_type, entity_id, 0);
  } else {
    SetObjectVersion(entity_type, entity_id, next_version);
  }

  std::string sql =
      "INSERT OR REPLACE INTO sync_outbox (mutation_id, account, device_id, "
      "entity_type, "
      "entity_id, op, payload, base_version, created_at, status) VALUES ('" +
      EscapeString(mutation_id) + "', '" + EscapeString(account) + "', '" +
      EscapeString(device_id) + "', '" + EscapeString(entity_type) + "', '" +
      EscapeString(entity_id) + "', '" + EscapeString(op.empty() ? "upsert" : op) + "', '" +
      EscapeString(payload) + "', " + std::to_string(base_version) +
      ", strftime('%Y-%m-%d %H:%M:%f','now'), 'pending')";

  if (ExecuteSql(sql)) {
    return mutation_id;
  }
  return "";
}

std::vector<SyncOutboxEntry> Database::GetPendingMutations(const std::string& account, int limit) {
  std::vector<SyncOutboxEntry> entries;
  if (!is_open_ || account.empty()) return entries;

  std::string sql =
      "SELECT mutation_id, account, device_id, entity_type, entity_id, op, "
      "payload, "
      "base_version, created_at, status FROM sync_outbox "
      "WHERE account = '" +
      EscapeString(account) +
      "' AND status = 'pending' "
      "ORDER BY created_at ASC LIMIT " +
      std::to_string(limit);

  sqlite3_stmt* stmt;
  if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return entries;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    SyncOutboxEntry entry;
    const char* mutation_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
    entry.mutation_id = mutation_id ? mutation_id : "";
    const char* acc = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    entry.account = acc ? acc : "";
    const char* dev_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    entry.device_id = dev_id ? dev_id : "";
    const char* ent_type = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    entry.entity_type = ent_type ? ent_type : "";
    const char* ent_id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
    entry.entity_id = ent_id ? ent_id : "";
    const char* op_val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
    entry.op = op_val ? op_val : "";
    const char* payload_val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
    entry.payload = payload_val ? payload_val : "";
    entry.base_version = sqlite3_column_int64(stmt, 7);
    const char* created_at = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
    entry.created_at = created_at ? created_at : "";
    const char* status_val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
    entry.status = status_val ? status_val : "";
    entries.push_back(entry);
  }

  sqlite3_finalize(stmt);
  return entries;
}

bool Database::RemoveMutation(const std::string& mutation_id) {
  if (!is_open_ || mutation_id.empty()) return false;

  std::string sql =
      "DELETE FROM sync_outbox WHERE mutation_id = '" + EscapeString(mutation_id) + "'";
  return ExecuteSql(sql);
}

bool Database::MarkMutationFailed(const std::string& mutation_id) {
  if (!is_open_ || mutation_id.empty()) return false;

  std::string sql = "UPDATE sync_outbox SET status = 'failed' WHERE mutation_id = '" +
                    EscapeString(mutation_id) + "'";
  return ExecuteSql(sql);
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

  std::string pragma_sql = "PRAGMA table_info(" + table + ")";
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

  std::string sql = "SELECT * FROM " + table;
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
