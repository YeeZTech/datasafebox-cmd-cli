#include "Database.h"
#include "DatabasePath.h"
#include "utils/JsonHelper.h"
#include <fstream>
#include <sstream>
#include <ctime>
#include <chrono>
#include <algorithm>
#include <cstdlib>

namespace {
bool isNullLiteral(const std::string& value) {
    return value == "null";
}

std::string normalizeNullableText(const std::string& value) {
    return isNullLiteral(value) ? "" : value;
}
} // namespace

Database& Database::getInstance() {
    static Database instance;
    return instance;
}

Database::Database() : m_db(nullptr), m_isOpen(false) {}

Database::~Database() {
    close();
}

bool Database::open() {
    if (m_isOpen) return true;
    
    std::string dbPath = DatabasePath::getDatabasePath();
    std::string dbDir = DatabasePath::getDatabaseDir();
    
    if (!DatabasePath::ensureDirectoryExists(dbDir)) {
        return false;
    }

    // Ensure Qt LocalStorage metadata file exists to keep compatibility with Qt client
    {
        std::string infoPath = DatabasePath::getDatabaseInfoPath();
        std::ifstream infoFile(infoPath);
        if (!infoFile.is_open()) {
            std::ofstream out(infoPath);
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
    
    int rc = sqlite3_open(dbPath.c_str(), &m_db);
    if (rc != SQLITE_OK) {
        if (m_db) {
            sqlite3_close(m_db);
            m_db = nullptr;
        }
        return false;
    }

    sqlite3_busy_timeout(m_db, 5000);
    
    m_isOpen = true;
    return initTables();
}

void Database::close() {
    if (m_db) {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
    m_isOpen = false;
}

bool Database::isOpen() const {
    return m_isOpen;
}

bool Database::executeSQL(const std::string& sql) {
    if (!m_isOpen || !m_db) return false;
    
    char* errMsg = nullptr;
    int rc = sqlite3_exec(m_db, sql.c_str(), nullptr, nullptr, &errMsg);
    
    if (rc != SQLITE_OK) {
        if (errMsg) {
            sqlite3_free(errMsg);
        }
        return false;
    }
    return true;
}

std::string Database::escapeString(const std::string& str) {
    std::string result;
    for (char c : str) {
        if (c == '\'') result += "''";
        else result += c;
    }
    return result;
}

bool Database::initTables() {
    const char* createTables = R"(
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

    return executeSQL(createTables);
}

// User operations
bool Database::registerUser(const std::string& username, const std::string& password) {
    if (!m_isOpen) return false;
    
    std::string sql = "INSERT INTO users (username, password) VALUES ('" +
                      escapeString(username) + "', '" + escapeString(password) + "')";
    return executeSQL(sql);
}

std::unique_ptr<User> Database::loginUser(const std::string& username, const std::string& password) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, username, created_at, token, refresh_token, auth_user_id, "
                      "auth_user_name, phone, email, avatar, last_login_time, is_set_password FROM users WHERE username = '" +
                      escapeString(username) + "' AND password = '" + escapeString(password) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<User> user;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        user = std::make_unique<User>();
        user->id = sqlite3_column_int(stmt, 0);
        user->username = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        user->createdAt = createdAt ? createdAt : "";
        const char* token = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        user->token = token ? token : "";
        const char* refreshToken = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        user->refreshToken = refreshToken ? refreshToken : "";
        const char* authUserId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        user->authUserId = authUserId ? authUserId : "";
        const char* authUserName = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        user->authUserName = authUserName ? authUserName : "";
        const char* phone = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        user->phone = phone ? phone : "";
        const char* email = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        user->email = email ? email : "";
        const char* avatar = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        user->avatar = avatar ? avatar : "";
        const char* lastLoginTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        user->lastLoginTime = lastLoginTime ? lastLoginTime : "";
        user->isSetPassword = sqlite3_column_int(stmt, 11) == 1;
    }
    
    sqlite3_finalize(stmt);
    return user;
}

std::unique_ptr<User> Database::getUserByUsername(const std::string& username) {
    if (!m_isOpen) return nullptr;

    std::string sql = "SELECT id, username, created_at, token, refresh_token, auth_user_id, "
                      "auth_user_name, phone, email, avatar, last_login_time, is_set_password FROM users WHERE username = '" +
                      escapeString(username) + "' ORDER BY id DESC LIMIT 1";

    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }

    std::unique_ptr<User> user;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        user = std::make_unique<User>();
        user->id = sqlite3_column_int(stmt, 0);
        user->username = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        user->createdAt = createdAt ? createdAt : "";
        const char* token = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        user->token = token ? token : "";
        const char* refreshToken = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        user->refreshToken = refreshToken ? refreshToken : "";
        const char* authUserId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        user->authUserId = authUserId ? authUserId : "";
        const char* authUserName = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        user->authUserName = authUserName ? authUserName : "";
        const char* phone = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        user->phone = phone ? phone : "";
        const char* email = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        user->email = email ? email : "";
        const char* avatar = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        user->avatar = avatar ? avatar : "";
        const char* lastLoginTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        user->lastLoginTime = lastLoginTime ? lastLoginTime : "";
        user->isSetPassword = sqlite3_column_int(stmt, 11) == 1;
    }

    sqlite3_finalize(stmt);
    return user;
}

bool Database::userExists(const std::string& username) {
    if (!m_isOpen) return false;
    
    std::string sql = "SELECT id FROM users WHERE LOWER(username) = LOWER('" +
                      escapeString(username) + "') LIMIT 1";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    
    bool exists = (sqlite3_step(stmt) == SQLITE_ROW);
    sqlite3_finalize(stmt);
    return exists;
}

bool Database::updateUserTokens(int userId,
                                const std::string& token,
                                const std::string& refreshToken) {
    if (!m_isOpen || userId <= 0) return false;

    std::string sql = "UPDATE users SET token = '" + escapeString(token) +
                      "', refresh_token = '" + escapeString(refreshToken) +
                      "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE id = " +
                      std::to_string(userId);
    return executeSQL(sql);
}

bool Database::updateUserInfo(int userId, const User& user) {
    if (!m_isOpen || userId <= 0) return false;

    std::string sql = "UPDATE users SET auth_user_id = '" + escapeString(user.authUserId) +
                      "', auth_user_name = '" + escapeString(user.authUserName) +
                      "', phone = '" + escapeString(user.phone) +
                      "', email = '" + escapeString(user.email) +
                      "', avatar = '" + escapeString(user.avatar) +
                      "', last_login_time = '" + escapeString(user.lastLoginTime) +
                      "', is_set_password = " + std::string(user.isSetPassword ? "1" : "0") +
                      ", updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE id = " +
                      std::to_string(userId);
    return executeSQL(sql);
}

// Session management
bool Database::saveSession(const std::string& username) {
    std::string sessionPath = DatabasePath::getSessionPath();
    std::string sessionDir = sessionPath.substr(0, sessionPath.find_last_of("/\\"));
    
    DatabasePath::ensureDirectoryExists(sessionDir);
    
    std::ofstream file(sessionPath);
    if (!file.is_open()) return false;
    
    file << username;
    file.close();
    return true;
}

std::string Database::loadSession() {
    std::string sessionPath = DatabasePath::getSessionPath();
    std::ifstream file(sessionPath);
    if (!file.is_open()) return "";
    
    std::string username;
    std::getline(file, username);
    file.close();
    return username;
}

bool Database::clearSession() {
    std::string sessionPath = DatabasePath::getSessionPath();
    return std::remove(sessionPath.c_str()) == 0 || errno == ENOENT;
}

// Security Domain operations
bool Database::addDomain(const Domain& domain) {
    if (!m_isOpen) return false;
    
    std::string sql = "INSERT INTO domain (domain_code, name, creator, status, payer, description, public_key, private_key, created_at, updated_at) VALUES ('" +
                      escapeString(domain.domainCode) + "', '" + escapeString(domain.name) + "', '" +
                      escapeString(domain.creator) + "', '" + escapeString(domain.status) + "', '" +
                      escapeString(domain.payer) + "', '" + escapeString(domain.description) + "', '" +
                      escapeString(domain.publicKey) + "', '" + escapeString(domain.privateKey) + "', '" +
                      escapeString(domain.createdAt) + "', '" + escapeString(domain.updatedAt) + "') "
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

    bool ok = executeSQL(sql);
    if (!ok) {
        return false;
    }

    // Keep existing visible_user rows and update by unique key (public_key, account)
    // so row ids remain stable across repeated domain sync/list operations.
    for (const auto& vu : domain.visibleUsers) {
        if (vu.account.empty()) {
            continue;
        }
        std::string insVu = "INSERT INTO visible_user (public_key, account, auth_user_id, auth_user_name) VALUES ('" +
                            escapeString(domain.publicKey) + "', '" + escapeString(vu.account) + "', '" +
                            escapeString(vu.authUserId) + "', '" + escapeString(vu.authUserName) + "') "
                            "ON CONFLICT(public_key, account) DO UPDATE SET "
                            "auth_user_id=excluded.auth_user_id, "
                            "auth_user_name=excluded.auth_user_name";
        executeSQL(insVu);
    }

    return true;
}

bool Database::updateDomain(const std::string& identifier, const Domain& domain) {
    if (!m_isOpen) return false;

    auto existing = findDomainByIdentifier(identifier);
    if (!existing || existing->publicKey.empty()) {
        return false;
    }

    std::string sql = "UPDATE domain SET domain_code = '" + escapeString(domain.domainCode) +
                      "', name = '" + escapeString(domain.name) +
                      "', creator = '" + escapeString(domain.creator) +
                      "', status = '" + escapeString(domain.status) +
                      "', payer = '" + escapeString(domain.payer) +
                      "', description = '" + escapeString(domain.description) +
                      "', private_key = '" + escapeString(domain.privateKey) +
                      "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE public_key = '" +
                      escapeString(existing->publicKey) + "'";

    bool ok = executeSQL(sql);
    if (!ok) {
        return false;
    }

    std::string delVu = "DELETE FROM visible_user WHERE public_key = '" + escapeString(existing->publicKey) + "'";
    executeSQL(delVu);

    for (const auto& vu : domain.visibleUsers) {
        if (vu.account.empty()) {
            continue;
        }
        std::string insVu = "INSERT OR REPLACE INTO visible_user (public_key, account, auth_user_id, auth_user_name) VALUES ('" +
                            escapeString(existing->publicKey) + "', '" + escapeString(vu.account) + "', '" +
                            escapeString(vu.authUserId) + "', '" + escapeString(vu.authUserName) + "')";
        executeSQL(insVu);
    }

    return true;
}

bool Database::removeDomain(const std::string& identifier) {
    if (!m_isOpen) return false;

    auto domain = findDomainByIdentifier(identifier);
    if (!domain || domain->publicKey.empty()) {
        return false;
    }

    std::string pubKey = domain->publicKey;

    std::string sqlVu = "DELETE FROM visible_user WHERE public_key = '" + escapeString(pubKey) + "'";
    std::string sqlEa = "DELETE FROM export_audit WHERE public_key = '" + escapeString(pubKey) + "'";

    std::string sqlDi = "DELETE FROM domain_instance WHERE domain_pub_key = '" + escapeString(pubKey) + "'";
    std::string sqlDomain = "DELETE FROM domain WHERE public_key = '" + escapeString(pubKey) + "'";

    return executeSQL(sqlVu) && executeSQL(sqlEa) && executeSQL(sqlDi) && executeSQL(sqlDomain);
}

std::vector<Domain> Database::getDomains(const std::string& statusFilter) {
    std::vector<Domain> domains;
    if (!m_isOpen) return domains;
    
    std::string sql = "SELECT id, domain_code, name, creator, status, payer, description, public_key, private_key, created_at, updated_at FROM domain";
    if (!statusFilter.empty()) {
        sql += " WHERE status = '" + escapeString(statusFilter) + "'";
    }
    sql += " ORDER BY created_at DESC";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return domains;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        Domain domain;
        domain.id = sqlite3_column_int64(stmt, 0);
        const char* domainCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        domain.domainCode = domainCode ? domainCode : "";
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
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        domain.publicKey = pubKey ? pubKey : "";
        const char* privateKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        domain.privateKey = privateKey ? privateKey : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        domain.createdAt = createdAt ? createdAt : "";
        const char* updatedAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        domain.updatedAt = updatedAt ? updatedAt : "";

        if (!domain.publicKey.empty()) {
            std::string vuSql = "SELECT id, account, auth_user_id, auth_user_name FROM visible_user WHERE public_key = '" + escapeString(domain.publicKey) + "'";
            sqlite3_stmt* vuStmt;
            if (sqlite3_prepare_v2(m_db, vuSql.c_str(), -1, &vuStmt, nullptr) == SQLITE_OK) {
                while (sqlite3_step(vuStmt) == SQLITE_ROW) {
                    const char* acc = reinterpret_cast<const char*>(sqlite3_column_text(vuStmt, 1));
                    const char* authUserId = reinterpret_cast<const char*>(sqlite3_column_text(vuStmt, 2));
                    const char* authUserName = reinterpret_cast<const char*>(sqlite3_column_text(vuStmt, 3));
                    if (acc) {
                        VisibleUser u;
                        u.id = sqlite3_column_int64(vuStmt, 0);
                        u.publicKey = domain.publicKey;
                        u.account = acc;
                        u.authUserId = authUserId ? authUserId : "";
                        u.authUserName = authUserName ? authUserName : "";
                        domain.visibleUsers.push_back(u);
                    }
                }
                sqlite3_finalize(vuStmt);
            }
        }
        
        domains.push_back(domain);
    }
    
    sqlite3_finalize(stmt);
    return domains;
}

std::unique_ptr<Domain> Database::findDomainByIdentifier(const std::string& identifier) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, domain_code, name, creator, status, payer, description, public_key, private_key, created_at, updated_at FROM domain "
                      "WHERE public_key = '" + escapeString(identifier) + "' OR domain_code = '" + escapeString(identifier) + "' OR id = '" + escapeString(identifier) + "' OR name = '" + escapeString(identifier) + "' LIMIT 1";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<Domain> domain;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        domain = std::make_unique<Domain>();
        domain->id = sqlite3_column_int64(stmt, 0);
        const char* domainCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        domain->domainCode = domainCode ? domainCode : "";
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
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        domain->publicKey = pubKey ? pubKey : "";
        const char* privateKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        domain->privateKey = privateKey ? privateKey : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        domain->createdAt = createdAt ? createdAt : "";
        const char* updatedAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        domain->updatedAt = updatedAt ? updatedAt : "";
    }
    
    sqlite3_finalize(stmt);
    return domain;
}

std::unique_ptr<Domain> Database::getDomain(const std::string& identifier) {
    auto domain = findDomainByIdentifier(identifier);
    if (!domain || domain->publicKey.empty()) {
        return nullptr;
    }

    std::string pubKey = domain->publicKey;

    // Load visible users
    {
        std::string vuSql = "SELECT id, account, auth_user_id, auth_user_name FROM visible_user WHERE public_key = '" + escapeString(pubKey) + "'";
        sqlite3_stmt* vuStmt;
        if (sqlite3_prepare_v2(m_db, vuSql.c_str(), -1, &vuStmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(vuStmt) == SQLITE_ROW) {
                const char* acc = reinterpret_cast<const char*>(sqlite3_column_text(vuStmt, 1));
                const char* authUserId = reinterpret_cast<const char*>(sqlite3_column_text(vuStmt, 2));
                const char* authUserName = reinterpret_cast<const char*>(sqlite3_column_text(vuStmt, 3));
                if (acc) {
                    VisibleUser u;
                    u.id = sqlite3_column_int64(vuStmt, 0);
                    u.publicKey = pubKey;
                    u.account = acc;
                    u.authUserId = authUserId ? authUserId : "";
                    u.authUserName = authUserName ? authUserName : "";
                    domain->visibleUsers.push_back(u);
                }
            }
            sqlite3_finalize(vuStmt);
        }
    }

    // Load instances
    domain->domainInstances = getDomainInstances(pubKey);

    // Load export audits
    {
        std::string sql = "SELECT id, apply_code, apply_type, instance_code, public_key, applicant, file_count, total_file_size, status, apply_time, reason, file_paths "
                          "FROM export_audit WHERE public_key = '" + escapeString(pubKey) + "' ORDER BY apply_time DESC";
        sqlite3_stmt* stmt;
        if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                ExporAudit audit;
                audit.id = sqlite3_column_int64(stmt, 0);
                const char* applyCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
                audit.applyCode = applyCode ? applyCode : "";
                audit.applyType = sqlite3_column_int(stmt, 2);
                const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
                audit.instanceCode = instanceCode ? instanceCode : "";
                const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
                audit.publicKey = pk ? pk : "";
                const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
                audit.applicant = applicant ? applicant : "";
                audit.fileCount = sqlite3_column_int(stmt, 6);
                audit.totalFileSize = sqlite3_column_int64(stmt, 7);
                const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
                audit.status = status ? status : "";
                const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
                audit.applyTime = applyTime ? applyTime : "";
                const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
                audit.reason = reason ? reason : "";
                const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
                if (filePaths) {
                    audit.fileItems = JsonHelper::jsonArrayToFileItems(filePaths);
                }
                domain->exporAudits.push_back(audit);
            }
            sqlite3_finalize(stmt);
        }
    }

    return domain;
}

bool Database::updateDomainStatus(const std::string& identifier, const std::string& status) {
    if (!m_isOpen) return false;

    auto domain = findDomainByIdentifier(identifier);
    if (!domain || domain->publicKey.empty()) {
        return false;
    }

    std::string sql = "UPDATE domain SET status = '" + escapeString(status) +
                      "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE public_key = '" +
                      escapeString(domain->publicKey) + "'";
    return executeSQL(sql);
}

bool Database::updateDomainStatusAndDescription(const std::string& identifier,
                                                const std::string& status,
                                                const std::string& description) {
    if (!m_isOpen) return false;

    auto domain = findDomainByIdentifier(identifier);
    if (!domain || domain->publicKey.empty()) {
        return false;
    }

    std::string sql = "UPDATE domain SET status = '" + escapeString(status) +
                      "', description = '" + escapeString(description) +
                      "', updated_at = strftime('%Y-%m-%d %H:%M:%f','now') WHERE public_key = '" +
                      escapeString(domain->publicKey) + "'";
    return executeSQL(sql);
}

// Instance operations
bool Database::saveDomainInstance(DomainInstance& detail) {
    if (!m_isOpen) return false;

    std::string extraJson = detail.extra;
    std::string sql;
    if (detail.id > 0) {
        sql = "INSERT OR REPLACE INTO domain_instance "
              "(id, instance_code, domain_pub_key, status, name, creator, disk_partition, created_at, duration, "
              "volumn_id, volumn_size, auth_file, acl, extra) VALUES (" +
              std::to_string(detail.id) + ", '" + escapeString(detail.instanceCode) + "', '" +
              escapeString(detail.domainPubKey) + "', '" +
              escapeString(detail.status) + "', '" + escapeString(detail.name) + "', '" +
              escapeString(detail.creator) + "', '" + escapeString(detail.diskPartition) + "', '" +
              escapeString(detail.createdAt) + "', '" + escapeString(detail.duration) + "', '" +
              escapeString(detail.volumnId) + "', " + std::to_string(detail.volumnSize) + ", '" +
              escapeString(detail.authFile) + "', '" + escapeString(detail.acl) + "', '" +
              escapeString(extraJson) + "')";
    } else {
        sql = "INSERT INTO domain_instance "
              "(instance_code, domain_pub_key, status, name, creator, disk_partition, created_at, duration, "
              "volumn_id, volumn_size, auth_file, acl, extra) VALUES ('" +
              escapeString(detail.instanceCode) + "', '" + escapeString(detail.domainPubKey) + "', '" +
              escapeString(detail.status) + "', '" + escapeString(detail.name) + "', '" +
              escapeString(detail.creator) + "', '" + escapeString(detail.diskPartition) + "', '" +
              escapeString(detail.createdAt) + "', '" + escapeString(detail.duration) + "', '" +
              escapeString(detail.volumnId) + "', " + std::to_string(detail.volumnSize) + ", '" +
              escapeString(detail.authFile) + "', '" + escapeString(detail.acl) + "', '" +
              escapeString(extraJson) + "')";
    }

    bool ok = executeSQL(sql);
    if (!ok) {
        return false;
    }
    if (detail.id <= 0) {
        detail.id = sqlite3_last_insert_rowid(m_db);
    }
    return true;
}

bool Database::updateDomainInstanceAuthFileAndAcl(const std::string& identifier,
                                                  const std::string& authFile,
                                                  const std::string& acl) {
    if (!m_isOpen) return false;

    std::string sql = "UPDATE domain_instance SET auth_file = '" + escapeString(authFile) +
                      "', acl = '" + escapeString(acl) +
                      "' WHERE id = '" + escapeString(identifier) +
                      "' OR instance_code = '" + escapeString(identifier) +
                      "' OR name = '" + escapeString(identifier) + "'";
    return executeSQL(sql);
}

std::unique_ptr<DomainInstance> Database::getDomainInstance(const std::string& identifier) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, instance_code, domain_pub_key, status, name, creator, disk_partition, created_at, "
                      "duration, volumn_id, volumn_size, auth_file, acl, extra FROM domain_instance "
                      "WHERE id = '" + escapeString(identifier) + "' OR instance_code = '" + escapeString(identifier) +
                      "' OR name = '" + escapeString(identifier) + "' ORDER BY created_at DESC LIMIT 1";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<DomainInstance> detail;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        detail = std::make_unique<DomainInstance>();
        detail->id = sqlite3_column_int64(stmt, 0);
        const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        detail->instanceCode = instanceCode ? instanceCode : "";
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        detail->domainPubKey = pubKey ? pubKey : "";
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        detail->status = status ? status : "";
        const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        detail->name = name ? name : "";
        const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        detail->creator = creator ? creator : "";
        const char* diskPartition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        detail->diskPartition = diskPartition ? diskPartition : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        detail->createdAt = createdAt ? createdAt : "";
        const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        detail->duration = duration ? duration : "";
        const char* volumnId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        detail->volumnId = volumnId ? volumnId : "";
        detail->volumnSize = sqlite3_column_int64(stmt, 10);
        const char* authFile = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        detail->authFile = authFile ? authFile : "";
        const char* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 12));
        detail->acl = acl ? acl : "";
        const char* extra = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 13));
        detail->extra = extra ? extra : "";

        detail->whitelist.clear();
        if (!detail->acl.empty()) {
            auto items = JsonHelper::parseJsonArray(detail->acl);
            for (const auto& item : items) {
                auto it = item.find("file_path");
                if (it != item.end() && !it->second.empty()) {
                    detail->whitelist.push_back(it->second);
                }
            }
        }
        
        detail->exportAudits = getExporAudits(detail->instanceCode.empty()
                                              ? std::to_string(detail->id)
                                              : detail->instanceCode);
    }
    
    sqlite3_finalize(stmt);
    return detail;
}

std::vector<DomainInstance> Database::getDomainInstances(const std::string& domainPubKey, const std::string& statusFilter) {
    std::vector<DomainInstance> instances;
    if (!m_isOpen) return instances;
    
    std::string sql = "SELECT id, instance_code, domain_pub_key, status, name, creator, disk_partition, created_at, "
                      "duration, volumn_id, volumn_size, auth_file, acl, extra FROM domain_instance";
    
    std::vector<std::string> conditions;
    if (!domainPubKey.empty()) {
        conditions.push_back("domain_pub_key = '" + escapeString(domainPubKey) + "'");
    }
    if (!statusFilter.empty()) {
        conditions.push_back("status = '" + escapeString(statusFilter) + "'");
    }
    
    if (!conditions.empty()) {
        sql += " WHERE " + conditions[0];
        for (size_t i = 1; i < conditions.size(); ++i) {
            sql += " AND " + conditions[i];
        }
    }
    
    sql += " ORDER BY created_at DESC";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return instances;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        DomainInstance detail;
        detail.id = sqlite3_column_int64(stmt, 0);
        const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        detail.instanceCode = instanceCode ? instanceCode : "";
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        detail.domainPubKey = pubKey ? pubKey : "";
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        detail.status = status ? status : "";
        const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        detail.name = name ? name : "";
        const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        detail.creator = creator ? creator : "";
        const char* diskPartition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        detail.diskPartition = diskPartition ? diskPartition : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        detail.createdAt = createdAt ? createdAt : "";
        const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        detail.duration = duration ? duration : "";
        const char* volumnId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        detail.volumnId = volumnId ? volumnId : "";
        detail.volumnSize = sqlite3_column_int64(stmt, 10);
        const char* authFile = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        detail.authFile = authFile ? authFile : "";
        const char* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 12));
        detail.acl = acl ? acl : "";
        const char* extra = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 13));
        detail.extra = extra ? extra : "";

        detail.whitelist.clear();
        if (!detail.acl.empty()) {
            auto items = JsonHelper::parseJsonArray(detail.acl);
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

bool Database::isVolumeIdUsed(const std::string& volumnId, bool* queryOk) {
    if (queryOk) *queryOk = false;
    if (!m_isOpen || volumnId.empty()) return false;

    const char* sql = "SELECT 1 FROM domain_instance WHERE volumn_id = ? LIMIT 1";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }

    sqlite3_bind_text(stmt, 1, volumnId.c_str(), -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    bool used = (rc == SQLITE_ROW);
    if (queryOk) {
        *queryOk = (rc == SQLITE_ROW || rc == SQLITE_DONE);
    }
    sqlite3_finalize(stmt);
    return used;
}

std::string Database::getInstanceIdByVolumeId(const std::string& volumnId) {
    if (!m_isOpen || volumnId.empty()) return "";

    const char* sql = "SELECT id FROM domain_instance WHERE volumn_id = ? ORDER BY created_at DESC LIMIT 1";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return "";
    }

    sqlite3_bind_text(stmt, 1, volumnId.c_str(), -1, SQLITE_TRANSIENT);
    std::string instanceId;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        instanceId = val ? val : "";
    }
    sqlite3_finalize(stmt);
    return instanceId;
}

std::string Database::getDiskPartitionByVolumeId(const std::string& volumnId) {
    if (!m_isOpen || volumnId.empty()) return "";

    const char* sql = "SELECT disk_partition FROM domain_instance WHERE volumn_id = ? ORDER BY created_at DESC LIMIT 1";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return "";
    }

    sqlite3_bind_text(stmt, 1, volumnId.c_str(), -1, SQLITE_TRANSIENT);
    std::string diskPartition;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* val = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        diskPartition = val ? val : "";
    }
    sqlite3_finalize(stmt);
    return diskPartition;
}

bool Database::updateInstanceStatus(const std::string& instanceId, const std::string& status) {
    if (!m_isOpen) return false;
    
    std::string sql = "UPDATE domain_instance SET status = '" + escapeString(status) +
                      "' WHERE id = '" + escapeString(instanceId) + "' OR name = '" + escapeString(instanceId) + "'";
    return executeSQL(sql);
}

bool Database::deleteInstance(const std::string& identifier) {
    if (!m_isOpen) return false;
    
    // Get instance detail first
    auto detail = getDomainInstance(identifier);
    if (!detail) return false;
    
    std::string instanceId = std::to_string(detail->id);
    std::string instanceCode = detail->instanceCode.empty() ? instanceId : detail->instanceCode;
    std::string sql1 = "DELETE FROM domain_instance WHERE id = '" + escapeString(instanceId) + "'";
    std::string sql3 = "DELETE FROM export_audit WHERE instance_code = '" + escapeString(instanceCode) + "'";
    
    return executeSQL(sql1) && executeSQL(sql3);
}

// Export request operations
bool Database::createExporAudit(ExporAudit& audit) {
    if (!m_isOpen) return false;

    std::string publicKeyVal = audit.publicKey;
    std::string applicantVal = audit.applicant;
    if (publicKeyVal.empty() || applicantVal.empty()) {
        auto instance = getDomainInstance(audit.instanceCode);
        if (!instance || instance->domainPubKey.empty()) {
            return false;
        }
        if (publicKeyVal.empty()) {
            publicKeyVal = instance->domainPubKey;
        }
        if (applicantVal.empty()) {
            applicantVal = instance->creator;
        }
    }
    
    std::string filePathsJson = JsonHelper::fileItemsToJsonArray(audit.fileItems);
    std::string reasonValue = normalizeNullableText(audit.reason);
    
    std::string sql;
    if (audit.id > 0) {
        sql = "INSERT OR REPLACE INTO export_audit (id, apply_code, apply_type, instance_code, public_key, applicant, file_count, total_file_size, status, "
              "apply_time, reason, file_paths) VALUES (" +
              std::to_string(audit.id) + ", '" + escapeString(audit.applyCode) + "', " +
              std::to_string(audit.applyType) + ", '" + escapeString(audit.instanceCode) + "', '" +
              escapeString(publicKeyVal) + "', '" + escapeString(applicantVal) + "', " +
              std::to_string(audit.fileCount) + ", " + std::to_string(audit.totalFileSize) + ", '" +
              escapeString(audit.status) + "', '" + escapeString(audit.applyTime) + "', '" +
              escapeString(reasonValue) + "', '" + escapeString(filePathsJson) + "')";
    } else {
        sql = "INSERT INTO export_audit (apply_code, apply_type, instance_code, public_key, applicant, file_count, total_file_size, status, "
              "apply_time, reason, file_paths) VALUES ('" +
              escapeString(audit.applyCode) + "', " + std::to_string(audit.applyType) + ", '" + escapeString(audit.instanceCode) + "', '" +
              escapeString(publicKeyVal) + "', '" + escapeString(applicantVal) + "', " +
              std::to_string(audit.fileCount) + ", " + std::to_string(audit.totalFileSize) + ", '" +
              escapeString(audit.status) + "', '" + escapeString(audit.applyTime) + "', '" +
              escapeString(reasonValue) + "', '" + escapeString(filePathsJson) + "')";
    }
    bool ok = executeSQL(sql);
    if (!ok) {
        return false;
    }
    if (audit.id <= 0) {
        audit.id = sqlite3_last_insert_rowid(m_db);
    }
    return true;
}

std::unique_ptr<ExporAudit> Database::getExporAudit(const std::string& auditId) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, apply_code, apply_type, instance_code, public_key, applicant, file_count, total_file_size, status, apply_time, reason, file_paths "
                      "FROM export_audit WHERE id = '" + escapeString(auditId) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<ExporAudit> request;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        request = std::make_unique<ExporAudit>();
        request->id = sqlite3_column_int64(stmt, 0);
        const char* applyCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        request->applyCode = applyCode ? applyCode : "";
        request->applyType = sqlite3_column_int(stmt, 2);
        const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        request->instanceCode = instanceCode ? instanceCode : "";
        const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        request->publicKey = pk ? pk : "";
        const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        request->applicant = applicant ? applicant : "";
        request->fileCount = sqlite3_column_int(stmt, 6);
        request->totalFileSize = sqlite3_column_int64(stmt, 7);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        request->status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        request->applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        request->reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        if (filePaths) {
            request->fileItems = JsonHelper::jsonArrayToFileItems(filePaths);
        }
    }
    
    sqlite3_finalize(stmt);
    return request;
}

std::unique_ptr<ExporAudit> Database::getExporAuditByApplyCode(const std::string& applyCode) {
    if (!m_isOpen || applyCode.empty()) return nullptr;

    std::string sql = "SELECT id, apply_code, apply_type, instance_code, public_key, applicant, file_count, total_file_size, status, apply_time, reason, file_paths "
                      "FROM export_audit WHERE apply_code = '" + escapeString(applyCode) + "' ORDER BY id DESC LIMIT 1";

    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }

    std::unique_ptr<ExporAudit> request;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        request = std::make_unique<ExporAudit>();
        request->id = sqlite3_column_int64(stmt, 0);
        const char* applyCodeText = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        request->applyCode = applyCodeText ? applyCodeText : "";
        request->applyType = sqlite3_column_int(stmt, 2);
        const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        request->instanceCode = instanceCode ? instanceCode : "";
        const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        request->publicKey = pk ? pk : "";
        const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        request->applicant = applicant ? applicant : "";
        request->fileCount = sqlite3_column_int(stmt, 6);
        request->totalFileSize = sqlite3_column_int64(stmt, 7);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        request->status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        request->applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        request->reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        if (filePaths) {
            request->fileItems = JsonHelper::jsonArrayToFileItems(filePaths);
        }
    }

    sqlite3_finalize(stmt);
    return request;
}

std::vector<ExporAudit> Database::getExporAudits(const std::string& instanceCode, int applyType) {
    std::vector<ExporAudit> requests;
    if (!m_isOpen) return requests;
    
    std::string sql = "SELECT id, apply_code, apply_type, instance_code, public_key, applicant, file_count, total_file_size, status, apply_time, reason, file_paths "
                      "FROM export_audit";
    std::vector<std::string> conditions;
    if (!instanceCode.empty()) {
        conditions.push_back("instance_code = '" + escapeString(instanceCode) + "'");
    }
    if (applyType >= 0) {
        conditions.push_back("apply_type = " + std::to_string(applyType));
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
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return requests;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ExporAudit request;
        request.id = sqlite3_column_int64(stmt, 0);
        const char* applyCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        request.applyCode = applyCode ? applyCode : "";
        request.applyType = sqlite3_column_int(stmt, 2);
        const char* instanceCodeVal = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        request.instanceCode = instanceCodeVal ? instanceCodeVal : "";
        const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        request.publicKey = pk ? pk : "";
        const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        request.applicant = applicant ? applicant : "";
        request.fileCount = sqlite3_column_int(stmt, 6);
        request.totalFileSize = sqlite3_column_int64(stmt, 7);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        request.status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        request.applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        request.reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        if (filePaths) {
            request.fileItems = JsonHelper::jsonArrayToFileItems(filePaths);
        }
        requests.push_back(request);
    }
    
    sqlite3_finalize(stmt);
    return requests;
}

bool Database::updateExporAuditStatus(const std::string& auditId, const std::string& status) {
    if (!m_isOpen) return false;
    
    std::string sql = "UPDATE export_audit SET status = '" + escapeString(status) +
                      "' WHERE id = '" + escapeString(auditId) + "'";
    return executeSQL(sql);
}

bool Database::updateExporAuditApplyInfo(const std::string& auditId, const std::string& applyCode, int applyType) {
    if (!m_isOpen) return false;

    std::string sql = "UPDATE export_audit SET apply_code = '" + escapeString(applyCode) +
                      "', apply_type = " + std::to_string(applyType) +
                      " WHERE id = '" + escapeString(auditId) + "'";
    return executeSQL(sql);
}

bool Database::updateExporAuditFileItems(const std::string& auditId, const std::vector<ExportFileItem>& items) {
    if (!m_isOpen) return false;

    std::string filePathsJson = JsonHelper::fileItemsToJsonArray(items);
    std::string sql = "UPDATE export_audit SET file_paths = '" + escapeString(filePathsJson) +
                      "' WHERE id = '" + escapeString(auditId) + "'";
    return executeSQL(sql);
}

std::vector<ExporAudit> Database::getPendingExporAudits(const std::string& domainPubKey) {
    std::vector<ExporAudit> requests;
    if (!m_isOpen) return requests;
    
    std::string sql = "SELECT id, apply_code, apply_type, instance_code, public_key, applicant, file_count, total_file_size, status, apply_time, reason, file_paths "
                      "FROM export_audit WHERE status = '待审核'";
    if (!domainPubKey.empty()) {
        sql += " AND public_key = '" + escapeString(domainPubKey) + "'";
    }
    sql += " ORDER BY apply_time DESC";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return requests;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ExporAudit request;
        request.id = sqlite3_column_int64(stmt, 0);
        const char* applyCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        request.applyCode = applyCode ? applyCode : "";
        request.applyType = sqlite3_column_int(stmt, 2);
        const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        request.instanceCode = instanceCode ? instanceCode : "";
        const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        request.publicKey = pk ? pk : "";
        const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        request.applicant = applicant ? applicant : "";
        request.fileCount = sqlite3_column_int(stmt, 6);
        request.totalFileSize = sqlite3_column_int64(stmt, 7);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        request.status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        request.applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        request.reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        if (filePaths) {
            request.fileItems = JsonHelper::jsonArrayToFileItems(filePaths);
        }
        requests.push_back(request);
    }
    
    sqlite3_finalize(stmt);
    return requests;
}

// Message operations
bool Database::addMessage(const Message& message) {
    if (!m_isOpen) return false;

    if (message.recipient.empty() || message.messageCode.empty()) {
        return false;
    }

    std::string sql = "INSERT INTO messages (recipient, message_code, content, read, created_at, extra_info) VALUES ('" +
                      escapeString(message.recipient) + "', '" + escapeString(message.messageCode) + "', '" +
                      escapeString(message.content) + "', " + (message.read ? "1" : "0") + ", '" +
                      escapeString(message.createdAt) + "', '" + escapeString(message.extraInfo) + "') "
                      "ON CONFLICT(recipient, message_code) DO UPDATE SET "
                      "content=excluded.content, "
                      "read=excluded.read, "
                      "created_at=excluded.created_at, "
                      "extra_info=excluded.extra_info";
    return executeSQL(sql);
}

std::vector<Message> Database::getMessages(const std::string& recipient, const std::string& filter) {
    std::vector<Message> messages;
    if (!m_isOpen) return messages;
    
    std::string sql = "SELECT id, recipient, message_code, content, read, created_at, extra_info FROM messages WHERE "
                      "recipient = '" + escapeString(recipient) + "'";
    if (filter == "unread") {
        sql += " AND read = 0";
    }
    sql += " ORDER BY created_at DESC";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return messages;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        Message msg;
        msg.id = sqlite3_column_int64(stmt, 0);
        const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        msg.recipient = recip ? recip : "";
        const char* messageCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        msg.messageCode = messageCode ? messageCode : "";
        const char* content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        msg.content = content ? content : "";
        msg.read = sqlite3_column_int(stmt, 4) == 1;
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        msg.createdAt = createdAt ? createdAt : "";
        const char* extraInfo = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        msg.extraInfo = extraInfo ? extraInfo : "";
        messages.push_back(msg);
    }
    
    sqlite3_finalize(stmt);
    return messages;
}

std::unique_ptr<Message> Database::getMessage(const std::string& messageId) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, recipient, message_code, content, read, created_at, extra_info FROM messages WHERE id = '" +
                      escapeString(messageId) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<Message> msg;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        msg = std::make_unique<Message>();
        msg->id = sqlite3_column_int64(stmt, 0);
        const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        msg->recipient = recip ? recip : "";
        const char* messageCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        msg->messageCode = messageCode ? messageCode : "";
        const char* content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        msg->content = content ? content : "";
        msg->read = sqlite3_column_int(stmt, 4) == 1;
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        msg->createdAt = createdAt ? createdAt : "";
        const char* extraInfo = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        msg->extraInfo = extraInfo ? extraInfo : "";
    }
    
    sqlite3_finalize(stmt);
    return msg;
}

std::unique_ptr<Message> Database::getMessageByCode(const std::string& recipient, const std::string& messageCode) {
    if (!m_isOpen) return nullptr;

    std::string sql = "SELECT id, recipient, message_code, content, read, created_at, extra_info FROM messages WHERE "
                      "recipient = '" + escapeString(recipient) + "' AND message_code = '" +
                      escapeString(messageCode) + "' LIMIT 1";

    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }

    std::unique_ptr<Message> msg;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        msg = std::make_unique<Message>();
        msg->id = sqlite3_column_int64(stmt, 0);
        const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        msg->recipient = recip ? recip : "";
        const char* code = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        msg->messageCode = code ? code : "";
        const char* content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        msg->content = content ? content : "";
        msg->read = sqlite3_column_int(stmt, 4) == 1;
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        msg->createdAt = createdAt ? createdAt : "";
        const char* extraInfo = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        msg->extraInfo = extraInfo ? extraInfo : "";
    }

    sqlite3_finalize(stmt);
    return msg;
}

bool Database::markMessageAsRead(const std::string& messageId) {
    if (!m_isOpen) return false;
    
    std::string sql = "UPDATE messages SET read = 1 WHERE id = '" + escapeString(messageId) + "'";
    return executeSQL(sql);
}

int Database::markAllMessagesAsRead(const std::string& recipient) {
    if (!m_isOpen) return 0;
    
    // Get count first
    std::string countSql = "SELECT COUNT(*) FROM messages WHERE read = 0 AND "
                           "recipient = '" + escapeString(recipient) + "'";
    
    sqlite3_stmt* stmt;
    int count = 0;
    if (sqlite3_prepare_v2(m_db, countSql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    
    std::string sql = "UPDATE messages SET read = 1 WHERE "
                      "recipient = '" + escapeString(recipient) + "'";
    executeSQL(sql);
    
    return count;
}

bool Database::deleteMessage(const std::string& messageId) {
    if (!m_isOpen) return false;
    
    std::string sql = "DELETE FROM messages WHERE id = '" + escapeString(messageId) + "'";
    return executeSQL(sql);
}

int Database::getUnreadCount(const std::string& recipient) {
    if (!m_isOpen) return 0;
    
    std::string sql = "SELECT COUNT(*) FROM messages WHERE read = 0 AND "
                      "recipient = '" + escapeString(recipient) + "'";
    
    sqlite3_stmt* stmt;
    int count = 0;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    
    return count;
}

// Audit operations
std::vector<DomainInstance> Database::getPendingInstances(const std::string& creatorUsername) {
    std::vector<DomainInstance> instances;
    if (!m_isOpen) return instances;
    
    std::string sql = "SELECT i.id, i.instance_code, i.domain_pub_key, i.status, i.name, i.creator, i.disk_partition, "
                      "i.created_at, i.duration, i.volumn_id, i.volumn_size FROM domain_instance i "
                      "JOIN domain d ON i.domain_pub_key = d.public_key "
                      "WHERE i.status = '待审核' AND d.creator = '" + escapeString(creatorUsername) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return instances;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        DomainInstance inst;
        inst.id = sqlite3_column_int64(stmt, 0);
        const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        inst.instanceCode = instanceCode ? instanceCode : "";
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        inst.domainPubKey = pubKey ? pubKey : "";
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        inst.status = status ? status : "";
        const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        inst.name = name ? name : "";
        const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        inst.creator = creator ? creator : "";
        const char* diskPartition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        inst.diskPartition = diskPartition ? diskPartition : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        inst.createdAt = createdAt ? createdAt : "";
        const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        inst.duration = duration ? duration : "";
        instances.push_back(inst);
    }
    
    sqlite3_finalize(stmt);
    return instances;
}

std::vector<ExporAudit> Database::getPendingApplyAuditsForCreator(const std::string& creatorUsername,
                                                                  int applyType) {
    std::vector<ExporAudit> requests;
    if (!m_isOpen) return requests;

    std::string sql = "SELECT e.id, e.apply_code, e.apply_type, e.instance_code, e.public_key, e.applicant, e.file_count, e.total_file_size, e.status, e.apply_time, e.reason, e.file_paths "
                      "FROM export_audit e JOIN domain d ON e.public_key = d.public_key "
                      "WHERE e.status = '待审核' AND d.creator = '" + escapeString(creatorUsername) + "'";
    if (applyType >= 0) {
        sql += " AND e.apply_type = " + std::to_string(applyType);
    }
    sql += " ORDER BY e.apply_time DESC";

    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return requests;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ExporAudit audit;
        const char* id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        audit.id = sqlite3_column_int64(stmt, 0);
        const char* applyCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        audit.applyCode = applyCode ? applyCode : "";
        audit.applyType = sqlite3_column_int(stmt, 2);
        const char* instanceCode = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        audit.instanceCode = instanceCode ? instanceCode : "";
        const char* pk = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        audit.publicKey = pk ? pk : "";
        const char* applicant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        audit.applicant = applicant ? applicant : "";
        audit.fileCount = sqlite3_column_int(stmt, 6);
        audit.totalFileSize = sqlite3_column_int64(stmt, 7);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        audit.status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        audit.applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        audit.reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        if (filePaths) {
            audit.fileItems = JsonHelper::jsonArrayToFileItems(filePaths);
        }
        requests.push_back(audit);
    }

    sqlite3_finalize(stmt);
    return requests;
}

// Sync state operations
std::string Database::getSyncState(const std::string& key) {
    if (!m_isOpen || key.empty()) return "";
    
    std::string sql = "SELECT value FROM sync_state WHERE key = '" + escapeString(key) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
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

bool Database::setSyncState(const std::string& key, const std::string& value) {
    if (!m_isOpen || key.empty()) return false;
    
    std::string sql = "INSERT OR REPLACE INTO sync_state (key, value) VALUES ('" +
                      escapeString(key) + "', '" + escapeString(value) + "')";
    return executeSQL(sql);
}

std::string Database::getDeviceId() {
    std::string stored = getSyncState("device_id");
    if (!stored.empty()) {
        return stored;
    }
    
    // Generate new device ID
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    std::string id = "DEV_" + std::to_string(ms) + "_" + std::to_string(rand() % 1000000);
    setSyncState("device_id", id);
    return id;
}

int64_t Database::getLastSyncSeq(const std::string& account) {
    if (account.empty()) return 0;
    std::string key = "last_seq_" + account;
    std::string val = getSyncState(key);
    if (val.empty()) return 0;
    try {
        return std::stoll(val);
    } catch (...) {
        return 0;
    }
}

bool Database::setLastSyncSeq(const std::string& account, int64_t seq) {
    if (account.empty()) return false;
    std::string key = "last_seq_" + account;
    return setSyncState(key, std::to_string(seq));
}

// Object version operations
int64_t Database::getObjectVersion(const std::string& entityType, const std::string& entityId) {
    if (!m_isOpen || entityType.empty() || entityId.empty()) return 0;
    
    std::string sql = "SELECT version FROM sync_object_version WHERE entity_type = '" +
                      escapeString(entityType) + "' AND entity_id = '" + escapeString(entityId) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    
    int64_t version = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        version = sqlite3_column_int64(stmt, 0);
    }
    
    sqlite3_finalize(stmt);
    return version;
}

bool Database::setObjectVersion(const std::string& entityType, const std::string& entityId, int64_t version) {
    if (!m_isOpen || entityType.empty() || entityId.empty()) return false;
    
    std::string sql = "INSERT OR REPLACE INTO sync_object_version (entity_type, entity_id, version, updated_at) VALUES ('" +
                      escapeString(entityType) + "', '" + escapeString(entityId) + "', " +
                      std::to_string(version) + ", strftime('%Y-%m-%d %H:%M:%f','now'))";
    return executeSQL(sql);
}

// Outbox operations
std::string Database::enqueueMutation(const std::string& account, const std::string& entityType,
                                      const std::string& entityId, const std::string& op,
                                      const std::string& payload) {
    if (!m_isOpen || account.empty() || entityType.empty() || entityId.empty()) {
        return "";
    }
    
    // Generate mutation ID
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    std::string mutationId = "m_" + std::to_string(ms) + "_" + std::to_string(rand() % 100000000);
    
    std::string deviceId = getDeviceId();
    int64_t baseVersion = getObjectVersion(entityType, entityId);
    int64_t nextVersion = baseVersion + 1;
    
    // Update local object version
    if (op == "delete") {
        setObjectVersion(entityType, entityId, 0);
    } else {
        setObjectVersion(entityType, entityId, nextVersion);
    }
    
    std::string sql = "INSERT OR REPLACE INTO sync_outbox (mutation_id, account, device_id, entity_type, "
                      "entity_id, op, payload, base_version, created_at, status) VALUES ('" +
                      escapeString(mutationId) + "', '" + escapeString(account) + "', '" +
                      escapeString(deviceId) + "', '" + escapeString(entityType) + "', '" +
                      escapeString(entityId) + "', '" + escapeString(op.empty() ? "upsert" : op) + "', '" +
                      escapeString(payload) + "', " + std::to_string(baseVersion) +
                      ", strftime('%Y-%m-%d %H:%M:%f','now'), 'pending')";
    
    if (executeSQL(sql)) {
        return mutationId;
    }
    return "";
}

std::vector<SyncOutboxEntry> Database::getPendingMutations(const std::string& account, int limit) {
    std::vector<SyncOutboxEntry> entries;
    if (!m_isOpen || account.empty()) return entries;
    
    std::string sql = "SELECT mutation_id, account, device_id, entity_type, entity_id, op, payload, "
                      "base_version, created_at, status FROM sync_outbox "
                      "WHERE account = '" + escapeString(account) + "' AND status = 'pending' "
                      "ORDER BY created_at ASC LIMIT " + std::to_string(limit);
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return entries;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        SyncOutboxEntry entry;
        const char* mutationId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        entry.mutationId = mutationId ? mutationId : "";
        const char* acc = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        entry.account = acc ? acc : "";
        const char* devId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        entry.deviceId = devId ? devId : "";
        const char* entType = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        entry.entityType = entType ? entType : "";
        const char* entId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        entry.entityId = entId ? entId : "";
        const char* opVal = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        entry.op = opVal ? opVal : "";
        const char* payloadVal = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        entry.payload = payloadVal ? payloadVal : "";
        entry.baseVersion = sqlite3_column_int64(stmt, 7);
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        entry.createdAt = createdAt ? createdAt : "";
        const char* statusVal = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 9));
        entry.status = statusVal ? statusVal : "";
        entries.push_back(entry);
    }
    
    sqlite3_finalize(stmt);
    return entries;
}

bool Database::removeMutation(const std::string& mutationId) {
    if (!m_isOpen || mutationId.empty()) return false;
    
    std::string sql = "DELETE FROM sync_outbox WHERE mutation_id = '" + escapeString(mutationId) + "'";
    return executeSQL(sql);
}

bool Database::markMutationFailed(const std::string& mutationId) {
    if (!m_isOpen || mutationId.empty()) return false;
    
    std::string sql = "UPDATE sync_outbox SET status = 'failed' WHERE mutation_id = '" +
                      escapeString(mutationId) + "'";
    return executeSQL(sql);
}

namespace {
bool isSafeIdentifier(const std::string& name) {
    if (name.empty()) return false;
    auto isAlpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    auto isDigit = [](char c) { return (c >= '0' && c <= '9'); };
    if (!(isAlpha(name.front()) || name.front() == '_')) return false;
    for (char c : name) {
        if (!(isAlpha(c) || isDigit(c) || c == '_')) return false;
    }
    return true;
}

std::string columnValueAsString(sqlite3_stmt* stmt, int index) {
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
} // namespace

bool Database::getTableData(const std::string& table,
                            std::vector<std::string>& columns,
                            std::vector<std::vector<std::string>>& rows) {
    if (!m_isOpen || !isSafeIdentifier(table)) return false;

    columns.clear();
    rows.clear();

    std::string pragmaSql = "PRAGMA table_info(" + table + ")";
    sqlite3_stmt* pragmaStmt;
    if (sqlite3_prepare_v2(m_db, pragmaSql.c_str(), -1, &pragmaStmt, nullptr) != SQLITE_OK) {
        return false;
    }

    while (sqlite3_step(pragmaStmt) == SQLITE_ROW) {
        const unsigned char* name = sqlite3_column_text(pragmaStmt, 1);
        if (name) {
            columns.emplace_back(reinterpret_cast<const char*>(name));
        }
    }
    sqlite3_finalize(pragmaStmt);

    if (columns.empty()) {
        return false;
    }

    std::string sql = "SELECT * FROM " + table;
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return false;
    }

    int colCount = sqlite3_column_count(stmt);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        std::vector<std::string> row;
        row.reserve(colCount);
        for (int i = 0; i < colCount; ++i) {
            row.push_back(columnValueAsString(stmt, i));
        }
        rows.push_back(std::move(row));
    }

    sqlite3_finalize(stmt);
    return true;
}

bool Database::listTables(std::vector<std::string>& tables) {
    if (!m_isOpen) return false;
    tables.clear();

    const char* sql = "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' ORDER BY name";
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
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
