#ifndef DATABASE_H
#define DATABASE_H

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <sqlite3.h>

struct User {
    int id;
    std::string username;
    std::string createdAt;
};

struct SecurityDomain {
    int id;
    std::string name;
    std::string pubKey;
    std::string color;
    int yPosition;
    std::string createdAt;
};

struct DomainDetail {
    std::string pubKey;
    std::string privateKey;  // ECC private key (hex string) for decryption
    std::string name;
    std::string creator;
    std::string status;
    std::string payer;
    std::string description;
    std::string createdAt;
    std::vector<std::map<std::string, std::string>> visibleUsers;
    std::vector<std::map<std::string, std::string>> instances;
    std::vector<std::map<std::string, std::string>> exportRequests;
};

struct InstanceDetail {
    std::string id;
    std::string domainPubKey;
    std::string status;
    std::string name;
    std::string creator;
    std::string diskPartition;
    std::string createdAt;
    std::string duration;
    std::string volumnId;
    long long volumnSize;
    std::string authFile;
    std::string acl;
    std::string extra;
    std::vector<std::map<std::string, std::string>> exportRequests;
    std::vector<std::string> whitelist;
};

struct ExportRequest {
    std::string id;
    std::string instanceId;
    int fileCount;
    long long totalFileSize;
    std::string status;
    std::string applyTime;
    std::string reason;
    std::vector<std::string> filePaths;
};

struct Message {
    std::string id;
    std::string recipient;
    std::string content;
    std::string type;
    std::string time;
    bool read;
};

class Database {
public:
    static Database& getInstance();
    
    bool open();
    void close();
    bool isOpen() const;
    
    // Initialize database tables
    bool initTables();
    
    // User operations
    bool registerUser(const std::string& username, const std::string& password);
    std::unique_ptr<User> loginUser(const std::string& username, const std::string& password);
    bool userExists(const std::string& username);
    
    // Session management
    bool saveSession(const std::string& username);
    std::string loadSession();
    bool clearSession();
    
    // Security Domain operations
    bool addSecurityDomain(const SecurityDomain& domain);
    bool updateSecurityDomain(const std::string& identifier, const SecurityDomain& domain);
    bool removeSecurityDomain(const std::string& identifier);
    std::vector<SecurityDomain> getSecurityDomains(const std::string& statusFilter = "");
    std::unique_ptr<SecurityDomain> findDomainByIdentifier(const std::string& identifier);
    
    // Domain Detail operations
    bool saveDomainDetail(const std::string& pubKey, const DomainDetail& detail);
    std::unique_ptr<DomainDetail> getDomainDetail(const std::string& pubKey);
    std::unique_ptr<DomainDetail> getDomainDetailByName(const std::string& name);
    bool updateDomainStatus(const std::string& pubKey, const std::string& status);
    
    // Instance operations
    bool saveInstanceDetail(const InstanceDetail& detail);
    std::unique_ptr<InstanceDetail> getInstanceDetail(const std::string& identifier);
    std::vector<InstanceDetail> getInstances(const std::string& domainPubKey = "", const std::string& statusFilter = "");
    bool updateInstanceStatus(const std::string& instanceId, const std::string& status);
    bool deleteInstance(const std::string& identifier);
    
    // Export request operations
    bool createExportRequest(const ExportRequest& request);
    std::unique_ptr<ExportRequest> getExportRequest(const std::string& exportId);
    std::vector<ExportRequest> getExportRequests(const std::string& instanceId = "");
    bool updateExportRequestStatus(const std::string& exportId, const std::string& status);
    std::vector<ExportRequest> getPendingExportRequests(const std::string& domainPubKey = "");
    
    // Message operations
    bool addMessage(const Message& message);
    std::vector<Message> getMessages(const std::string& recipient, const std::string& filter = "all");
    std::unique_ptr<Message> getMessage(const std::string& messageId);
    bool markMessageAsRead(const std::string& messageId);
    int markAllMessagesAsRead(const std::string& recipient);
    bool deleteMessage(const std::string& messageId);
    int getUnreadCount(const std::string& recipient);
    
    // Audit operations - get pending items for domain creators
    std::vector<InstanceDetail> getPendingInstances(const std::string& creatorUsername);
    std::vector<ExportRequest> getPendingExportsForCreator(const std::string& creatorUsername);

private:
    Database();
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    
    sqlite3* m_db;
    bool m_isOpen;
    
    bool executeSQL(const std::string& sql);
    std::string escapeString(const std::string& str);
};

#endif // DATABASE_H
