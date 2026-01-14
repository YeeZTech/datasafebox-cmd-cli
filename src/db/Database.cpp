#include "Database.h"
#include "DatabasePath.h"
#include "../utils/JsonHelper.h"
#include <fstream>
#include <sstream>
#include <iostream>
#include <ctime>
#include <algorithm>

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
    
    std::cout << "db path: " << dbPath << std::endl;
    int rc = sqlite3_open(dbPath.c_str(), &m_db);
    if (rc != SQLITE_OK) {
        if (m_db) {
            sqlite3_close(m_db);
            m_db = nullptr;
        }
        return false;
    }
    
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
        CREATE TABLE IF NOT EXISTS security_domains(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL,
            color TEXT,
            y_position INTEGER,
            pub_key TEXT NOT NULL UNIQUE,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP
        );
        
        CREATE TABLE IF NOT EXISTS security_instances(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            name TEXT NOT NULL,
            color TEXT,
            y_position INTEGER,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP
        );
        
        CREATE TABLE IF NOT EXISTS domain_details(
            pub_key TEXT PRIMARY KEY,
            detail_data TEXT,
            updated_at TEXT DEFAULT CURRENT_TIMESTAMP
        );
        
        CREATE TABLE IF NOT EXISTS instance_details(
            id TEXT PRIMARY KEY,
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
            extra TEXT
        );
        
        CREATE TABLE IF NOT EXISTS users(
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT NOT NULL UNIQUE,
            password TEXT NOT NULL,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP
        );
        
        CREATE TABLE IF NOT EXISTS export_requests(
            id TEXT PRIMARY KEY,
            instance_id TEXT NOT NULL,
            file_count INTEGER NOT NULL,
            total_file_size INTEGER NOT NULL,
            status TEXT NOT NULL,
            apply_time TEXT NOT NULL,
            reason TEXT,
            file_paths TEXT
        );
        
        CREATE TABLE IF NOT EXISTS messages(
            id TEXT PRIMARY KEY,
            recipient TEXT,
            content TEXT NOT NULL,
            type TEXT DEFAULT 'info',
            time TEXT NOT NULL,
            read INTEGER DEFAULT 0,
            created_at TEXT DEFAULT CURRENT_TIMESTAMP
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
    
    std::string sql = "SELECT id, username, created_at FROM users WHERE username = '" +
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
bool Database::addSecurityDomain(const SecurityDomain& domain) {
    if (!m_isOpen) return false;
    
    std::string sql = "INSERT OR REPLACE INTO security_domains (name, color, y_position, pub_key) VALUES ('" +
                      escapeString(domain.name) + "', '" + escapeString(domain.color) + "', " +
                      std::to_string(domain.yPosition) + ", '" + escapeString(domain.pubKey) + "')";
    return executeSQL(sql);
}

bool Database::updateSecurityDomain(const std::string& identifier, const SecurityDomain& domain) {
    if (!m_isOpen) return false;
    
    std::string sql = "UPDATE security_domains SET name = '" + escapeString(domain.name) +
                      "', color = '" + escapeString(domain.color) +
                      "' WHERE pub_key = '" + escapeString(identifier) +
                      "' OR name = '" + escapeString(identifier) + "'";
    return executeSQL(sql);
}

bool Database::removeSecurityDomain(const std::string& identifier) {
    if (!m_isOpen) return false;
    
    std::string sql1 = "DELETE FROM security_domains WHERE pub_key = '" + escapeString(identifier) +
                       "' OR name = '" + escapeString(identifier) + "'";
    std::string sql2 = "DELETE FROM domain_details WHERE pub_key = '" + escapeString(identifier) + "'";
    
    return executeSQL(sql1) && executeSQL(sql2);
}

std::vector<SecurityDomain> Database::getSecurityDomains(const std::string& statusFilter) {
    std::vector<SecurityDomain> domains;
    if (!m_isOpen) return domains;
    
    std::string sql = "SELECT id, name, color, y_position, pub_key, created_at FROM security_domains ORDER BY y_position";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return domains;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        SecurityDomain domain;
        domain.id = sqlite3_column_int(stmt, 0);
        domain.name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* color = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        domain.color = color ? color : "";
        domain.yPosition = sqlite3_column_int(stmt, 3);
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        domain.pubKey = pubKey ? pubKey : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        domain.createdAt = createdAt ? createdAt : "";
        
        // Apply status filter if provided
        if (!statusFilter.empty()) {
            auto detail = getDomainDetail(domain.pubKey);
            if (detail && detail->status != statusFilter) {
                continue;
            }
        }
        
        domains.push_back(domain);
    }
    
    sqlite3_finalize(stmt);
    return domains;
}

std::unique_ptr<SecurityDomain> Database::findDomainByIdentifier(const std::string& identifier) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, name, color, y_position, pub_key, created_at FROM security_domains "
                      "WHERE pub_key = '" + escapeString(identifier) + "' OR name = '" + escapeString(identifier) + "' LIMIT 1";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<SecurityDomain> domain;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        domain = std::make_unique<SecurityDomain>();
        domain->id = sqlite3_column_int(stmt, 0);
        domain->name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* color = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        domain->color = color ? color : "";
        domain->yPosition = sqlite3_column_int(stmt, 3);
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        domain->pubKey = pubKey ? pubKey : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        domain->createdAt = createdAt ? createdAt : "";
    }
    
    sqlite3_finalize(stmt);
    return domain;
}

// Domain Detail operations
bool Database::saveDomainDetail(const std::string& pubKey, const DomainDetail& detail) {
    if (!m_isOpen) return false;
    
    std::string jsonData = JsonHelper::domainDetailToJson(detail);
    std::string sql = "INSERT OR REPLACE INTO domain_details (pub_key, detail_data, updated_at) VALUES ('" +
                      escapeString(pubKey) + "', '" + escapeString(jsonData) + "', datetime('now'))";
    return executeSQL(sql);
}

std::unique_ptr<DomainDetail> Database::getDomainDetail(const std::string& pubKey) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT detail_data FROM domain_details WHERE pub_key = '" + escapeString(pubKey) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<DomainDetail> detail;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* data = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (data) {
            detail = JsonHelper::jsonToDomainDetail(data);
            if (detail) {
                detail->pubKey = pubKey;
            }
        }
    }
    
    sqlite3_finalize(stmt);
    return detail;
}

std::unique_ptr<DomainDetail> Database::getDomainDetailByName(const std::string& name) {
    auto domain = findDomainByIdentifier(name);
    if (domain && !domain->pubKey.empty()) {
        return getDomainDetail(domain->pubKey);
    }
    return nullptr;
}

bool Database::updateDomainStatus(const std::string& pubKey, const std::string& status) {
    auto detail = getDomainDetail(pubKey);
    if (!detail) return false;
    
    detail->status = status;
    return saveDomainDetail(pubKey, *detail);
}

// Instance operations
bool Database::saveInstanceDetail(const InstanceDetail& detail) {
    if (!m_isOpen) return false;
    
    std::string whitelistJson = JsonHelper::vectorToJsonArray(detail.whitelist);
    std::string extraJson = detail.extra.empty() ? "{\"whitelist\":" + whitelistJson + "}" : detail.extra;
    
    std::string sql = "INSERT OR REPLACE INTO instance_details "
                      "(id, domain_pub_key, status, name, creator, disk_partition, created_at, duration, "
                      "volumn_id, volumn_size, auth_file, acl, extra) VALUES ('" +
                      escapeString(detail.id) + "', '" + escapeString(detail.domainPubKey) + "', '" +
                      escapeString(detail.status) + "', '" + escapeString(detail.name) + "', '" +
                      escapeString(detail.creator) + "', '" + escapeString(detail.diskPartition) + "', '" +
                      escapeString(detail.createdAt) + "', '" + escapeString(detail.duration) + "', '" +
                      escapeString(detail.volumnId) + "', " + std::to_string(detail.volumnSize) + ", '" +
                      escapeString(detail.authFile) + "', '" + escapeString(detail.acl) + "', '" +
                      escapeString(extraJson) + "')";
    
    bool result = executeSQL(sql);
    
    // Also add to security_instances table
    if (result) {
        std::string sql2 = "INSERT OR IGNORE INTO security_instances (name) VALUES ('" +
                          escapeString(detail.name) + "')";
        executeSQL(sql2);
    }
    
    return result;
}

std::unique_ptr<InstanceDetail> Database::getInstanceDetail(const std::string& identifier) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, domain_pub_key, status, name, creator, disk_partition, created_at, "
                      "duration, volumn_id, volumn_size, auth_file, acl, extra FROM instance_details "
                      "WHERE id = '" + escapeString(identifier) + "' OR name = '" + escapeString(identifier) + "' LIMIT 1";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<InstanceDetail> detail;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        detail = std::make_unique<InstanceDetail>();
        detail->id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        detail->domainPubKey = pubKey ? pubKey : "";
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        detail->status = status ? status : "";
        const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        detail->name = name ? name : "";
        const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        detail->creator = creator ? creator : "";
        const char* diskPartition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        detail->diskPartition = diskPartition ? diskPartition : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        detail->createdAt = createdAt ? createdAt : "";
        const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        detail->duration = duration ? duration : "";
        const char* volumnId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        detail->volumnId = volumnId ? volumnId : "";
        detail->volumnSize = sqlite3_column_int64(stmt, 9);
        const char* authFile = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        detail->authFile = authFile ? authFile : "";
        const char* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        detail->acl = acl ? acl : "";
        const char* extra = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 12));
        detail->extra = extra ? extra : "";
        
        // Parse whitelist from extra JSON
        detail->whitelist = JsonHelper::parseWhitelistFromExtra(detail->extra);
        
        // Load export requests for this instance
        detail->exportRequests = {};
        auto exports = getExportRequests(detail->id);
        for (const auto& exp : exports) {
            std::map<std::string, std::string> expMap;
            expMap["id"] = exp.id;
            expMap["fileCount"] = std::to_string(exp.fileCount);
            expMap["totalFileSize"] = std::to_string(exp.totalFileSize);
            expMap["status"] = exp.status;
            expMap["applyTime"] = exp.applyTime;
            expMap["reason"] = exp.reason;
            detail->exportRequests.push_back(expMap);
        }
    }
    
    sqlite3_finalize(stmt);
    return detail;
}

std::vector<InstanceDetail> Database::getInstances(const std::string& domainPubKey, const std::string& statusFilter) {
    std::vector<InstanceDetail> instances;
    if (!m_isOpen) return instances;
    
    std::string sql = "SELECT id, domain_pub_key, status, name, creator, disk_partition, created_at, "
                      "duration, volumn_id, volumn_size, auth_file, acl, extra FROM instance_details";
    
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
        InstanceDetail detail;
        detail.id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        detail.domainPubKey = pubKey ? pubKey : "";
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        detail.status = status ? status : "";
        const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        detail.name = name ? name : "";
        const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        detail.creator = creator ? creator : "";
        const char* diskPartition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        detail.diskPartition = diskPartition ? diskPartition : "";
        const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        detail.createdAt = createdAt ? createdAt : "";
        const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        detail.duration = duration ? duration : "";
        const char* volumnId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 8));
        detail.volumnId = volumnId ? volumnId : "";
        detail.volumnSize = sqlite3_column_int64(stmt, 9);
        const char* authFile = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 10));
        detail.authFile = authFile ? authFile : "";
        const char* acl = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 11));
        detail.acl = acl ? acl : "";
        const char* extra = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 12));
        detail.extra = extra ? extra : "";
        
        instances.push_back(detail);
    }
    
    sqlite3_finalize(stmt);
    return instances;
}

bool Database::updateInstanceStatus(const std::string& instanceId, const std::string& status) {
    if (!m_isOpen) return false;
    
    std::string sql = "UPDATE instance_details SET status = '" + escapeString(status) +
                      "' WHERE id = '" + escapeString(instanceId) + "' OR name = '" + escapeString(instanceId) + "'";
    return executeSQL(sql);
}

bool Database::deleteInstance(const std::string& identifier) {
    if (!m_isOpen) return false;
    
    // Get instance detail first
    auto detail = getInstanceDetail(identifier);
    if (!detail) return false;
    
    std::string sql1 = "DELETE FROM instance_details WHERE id = '" + escapeString(detail->id) + "'";
    std::string sql2 = "DELETE FROM security_instances WHERE name = '" + escapeString(detail->name) + "'";
    std::string sql3 = "DELETE FROM export_requests WHERE instance_id = '" + escapeString(detail->id) + "'";
    
    return executeSQL(sql1) && executeSQL(sql2) && executeSQL(sql3);
}

// Export request operations
bool Database::createExportRequest(const ExportRequest& request) {
    if (!m_isOpen) return false;
    
    std::string filePathsJson = JsonHelper::vectorToJsonArray(request.filePaths);
    
    std::string sql = "INSERT INTO export_requests (id, instance_id, file_count, total_file_size, status, "
                      "apply_time, reason, file_paths) VALUES ('" +
                      escapeString(request.id) + "', '" + escapeString(request.instanceId) + "', " +
                      std::to_string(request.fileCount) + ", " + std::to_string(request.totalFileSize) + ", '" +
                      escapeString(request.status) + "', '" + escapeString(request.applyTime) + "', '" +
                      escapeString(request.reason) + "', '" + escapeString(filePathsJson) + "')";
    return executeSQL(sql);
}

std::unique_ptr<ExportRequest> Database::getExportRequest(const std::string& exportId) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, instance_id, file_count, total_file_size, status, apply_time, reason, file_paths "
                      "FROM export_requests WHERE id = '" + escapeString(exportId) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<ExportRequest> request;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        request = std::make_unique<ExportRequest>();
        request->id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        request->instanceId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        request->fileCount = sqlite3_column_int(stmt, 2);
        request->totalFileSize = sqlite3_column_int64(stmt, 3);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        request->status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        request->applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        request->reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        if (filePaths) {
            request->filePaths = JsonHelper::jsonArrayToVector(filePaths);
        }
    }
    
    sqlite3_finalize(stmt);
    return request;
}

std::vector<ExportRequest> Database::getExportRequests(const std::string& instanceId) {
    std::vector<ExportRequest> requests;
    if (!m_isOpen) return requests;
    
    std::string sql = "SELECT id, instance_id, file_count, total_file_size, status, apply_time, reason, file_paths "
                      "FROM export_requests";
    if (!instanceId.empty()) {
        sql += " WHERE instance_id = '" + escapeString(instanceId) + "'";
    }
    sql += " ORDER BY apply_time DESC";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return requests;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ExportRequest request;
        request.id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        request.instanceId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        request.fileCount = sqlite3_column_int(stmt, 2);
        request.totalFileSize = sqlite3_column_int64(stmt, 3);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        request.status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        request.applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        request.reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        if (filePaths) {
            request.filePaths = JsonHelper::jsonArrayToVector(filePaths);
        }
        requests.push_back(request);
    }
    
    sqlite3_finalize(stmt);
    return requests;
}

bool Database::updateExportRequestStatus(const std::string& exportId, const std::string& status) {
    if (!m_isOpen) return false;
    
    std::string sql = "UPDATE export_requests SET status = '" + escapeString(status) +
                      "' WHERE id = '" + escapeString(exportId) + "'";
    return executeSQL(sql);
}

std::vector<ExportRequest> Database::getPendingExportRequests(const std::string& domainPubKey) {
    std::vector<ExportRequest> requests;
    if (!m_isOpen) return requests;
    
    std::string sql = "SELECT e.id, e.instance_id, e.file_count, e.total_file_size, e.status, "
                      "e.apply_time, e.reason, e.file_paths FROM export_requests e "
                      "JOIN instance_details i ON e.instance_id = i.id "
                      "WHERE e.status = '待审核'";
    if (!domainPubKey.empty()) {
        sql += " AND i.domain_pub_key = '" + escapeString(domainPubKey) + "'";
    }
    sql += " ORDER BY e.apply_time DESC";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return requests;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ExportRequest request;
        request.id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        request.instanceId = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        request.fileCount = sqlite3_column_int(stmt, 2);
        request.totalFileSize = sqlite3_column_int64(stmt, 3);
        const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        request.status = status ? status : "";
        const char* applyTime = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
        request.applyTime = applyTime ? applyTime : "";
        const char* reason = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
        request.reason = reason ? reason : "";
        const char* filePaths = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
        if (filePaths) {
            request.filePaths = JsonHelper::jsonArrayToVector(filePaths);
        }
        requests.push_back(request);
    }
    
    sqlite3_finalize(stmt);
    return requests;
}

// Message operations
bool Database::addMessage(const Message& message) {
    if (!m_isOpen) return false;
    
    std::string sql = "INSERT INTO messages (id, recipient, content, type, time, read) VALUES ('" +
                      escapeString(message.id) + "', '" + escapeString(message.recipient) + "', '" +
                      escapeString(message.content) + "', '" + escapeString(message.type) + "', '" +
                      escapeString(message.time) + "', " + (message.read ? "1" : "0") + ")";
    return executeSQL(sql);
}

std::vector<Message> Database::getMessages(const std::string& recipient, const std::string& filter) {
    std::vector<Message> messages;
    if (!m_isOpen) return messages;
    
    std::string sql = "SELECT id, recipient, content, type, time, read FROM messages WHERE "
                      "(recipient = '" + escapeString(recipient) + "' OR recipient = '' OR recipient IS NULL)";
    if (filter == "unread") {
        sql += " AND read = 0";
    }
    sql += " ORDER BY time DESC";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return messages;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        Message msg;
        msg.id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        msg.recipient = recip ? recip : "";
        msg.content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        const char* type = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        msg.type = type ? type : "info";
        msg.time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        msg.read = sqlite3_column_int(stmt, 5) == 1;
        messages.push_back(msg);
    }
    
    sqlite3_finalize(stmt);
    return messages;
}

std::unique_ptr<Message> Database::getMessage(const std::string& messageId) {
    if (!m_isOpen) return nullptr;
    
    std::string sql = "SELECT id, recipient, content, type, time, read FROM messages WHERE id = '" +
                      escapeString(messageId) + "'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return nullptr;
    }
    
    std::unique_ptr<Message> msg;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        msg = std::make_unique<Message>();
        msg->id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* recip = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        msg->recipient = recip ? recip : "";
        msg->content = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        const char* type = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
        msg->type = type ? type : "info";
        msg->time = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
        msg->read = sqlite3_column_int(stmt, 5) == 1;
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
                           "(recipient = '" + escapeString(recipient) + "' OR recipient = '' OR recipient IS NULL)";
    
    sqlite3_stmt* stmt;
    int count = 0;
    if (sqlite3_prepare_v2(m_db, countSql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            count = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    
    std::string sql = "UPDATE messages SET read = 1 WHERE "
                      "(recipient = '" + escapeString(recipient) + "' OR recipient = '' OR recipient IS NULL)";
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
                      "(recipient = '" + escapeString(recipient) + "' OR recipient = '' OR recipient IS NULL)";
    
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
std::vector<InstanceDetail> Database::getPendingInstances(const std::string& creatorUsername) {
    std::vector<InstanceDetail> instances;
    if (!m_isOpen) return instances;
    
    // Get all domains created by this user
    std::string sql = "SELECT i.id, i.domain_pub_key, i.status, i.name, i.creator, i.disk_partition, "
                      "i.created_at, i.duration, i.volumn_id, i.volumn_size FROM instance_details i "
                      "JOIN domain_details d ON i.domain_pub_key = d.pub_key "
                      "WHERE i.status = '待审核'";
    
    sqlite3_stmt* stmt;
    if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return instances;
    }
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        // Check if this domain belongs to the creator
        const char* pubKey = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        if (pubKey) {
            auto detail = getDomainDetail(pubKey);
            if (detail && detail->creator == creatorUsername) {
                InstanceDetail inst;
                inst.id = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
                inst.domainPubKey = pubKey;
                const char* status = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
                inst.status = status ? status : "";
                const char* name = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
                inst.name = name ? name : "";
                const char* creator = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 4));
                inst.creator = creator ? creator : "";
                const char* diskPartition = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 5));
                inst.diskPartition = diskPartition ? diskPartition : "";
                const char* createdAt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 6));
                inst.createdAt = createdAt ? createdAt : "";
                const char* duration = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 7));
                inst.duration = duration ? duration : "";
                instances.push_back(inst);
            }
        }
    }
    
    sqlite3_finalize(stmt);
    return instances;
}

std::vector<ExportRequest> Database::getPendingExportsForCreator(const std::string& creatorUsername) {
    std::vector<ExportRequest> requests;
    if (!m_isOpen) return requests;
    
    // Get all pending export requests for domains created by this user
    auto allPending = getPendingExportRequests();
    
    for (const auto& req : allPending) {
        auto instance = getInstanceDetail(req.instanceId);
        if (instance) {
            auto domainDetail = getDomainDetail(instance->domainPubKey);
            if (domainDetail && domainDetail->creator == creatorUsername) {
                requests.push_back(req);
            }
        }
    }
    
    return requests;
}
