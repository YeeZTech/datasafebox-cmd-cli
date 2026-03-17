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
    std::string token;
    std::string refreshToken;
    std::string authUserId;
    std::string authUserName;
    std::string phone;
    std::string email;
    std::string avatar;
    std::string lastLoginTime;
    bool isSetPassword = false;
};

struct ExportFileItem {
    std::string fileCode;
    std::string fileName;
    std::string filePath;
    std::string fileHash;
    std::string approveSig;
    long long fileSize = 0;
};

struct ExporAudit {
    long long id = 0;
    std::string applyCode;
    int applyType = 0;
    std::string instanceCode;
    std::string publicKey;
    std::string applicant;
    int fileCount;
    long long totalFileSize;
    std::string status;
    std::string applyTime;
    std::string reason;
    std::vector<ExportFileItem> fileItems;
};

struct DomainInstance {
    long long id = 0;
    std::string instanceCode;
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
    std::vector<ExporAudit> exportAudits;
    std::vector<std::string> whitelist;
};

struct VisibleUser {
    long long id = 0;
    std::string publicKey;
    std::string account;
    std::string authUserId;
    std::string authUserName;
};

struct Domain {
    long long id = 0;
    std::string domainCode;
    std::string name;
    std::string creator;
    std::string status;
    std::string payer;
    std::string description;
    std::string publicKey;
    std::string privateKey;
    std::string createdAt;
    std::string updatedAt;
    std::vector<VisibleUser> visibleUsers;
    std::vector<DomainInstance> domainInstances;
    std::vector<ExporAudit> exporAudits;
};

struct Message {
    long long id = 0;
    std::string recipient;
    std::string messageCode;
    std::string content;
    bool read = false;
    std::string createdAt;
    std::string extraInfo;
};


struct SyncOutboxEntry {
    std::string mutationId;
    std::string account;
    std::string deviceId;
    std::string entityType;
    std::string entityId;
    std::string op;
    std::string payload;
    int64_t baseVersion;
    std::string createdAt;
    std::string status;
};

struct SyncObjectVersion {
    std::string entityType;
    std::string entityId;
    int64_t version;
    std::string updatedAt;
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
    std::unique_ptr<User> getUserByUsername(const std::string& username);
    bool userExists(const std::string& username);
    bool updateUserTokens(int userId, const std::string& token, const std::string& refreshToken);
    bool updateUserInfo(int userId, const User& user);
    
    // Session management
    bool saveSession(const std::string& username);
    std::string loadSession();
    bool clearSession();
    
    // Domain operations
    bool addDomain(const Domain& domain);
    bool updateDomain(const std::string& identifier, const Domain& domain);
    bool removeDomain(const std::string& identifier);
    std::vector<Domain> getDomains(const std::string& statusFilter = "");
    std::unique_ptr<Domain> findDomainByIdentifier(const std::string& identifier);
    std::unique_ptr<Domain> getDomain(const std::string& identifier);
    bool updateDomainStatus(const std::string& identifier, const std::string& status);
    bool updateDomainStatusAndDescription(const std::string& identifier,
                                          const std::string& status,
                                          const std::string& description);
    
    // Instance operations
    bool saveDomainInstance(DomainInstance& detail);
    bool updateDomainInstanceAuthFileAndAcl(const std::string& identifier,
                                            const std::string& authFile,
                                            const std::string& acl);
    std::unique_ptr<DomainInstance> getDomainInstance(const std::string& identifier);
    std::vector<DomainInstance> getDomainInstances(const std::string& domainPubKey = "", const std::string& statusFilter = "");
    bool isVolumeIdUsed(const std::string& volumnId, bool* queryOk = nullptr);
    std::string getInstanceIdByVolumeId(const std::string& volumnId);
    std::string getDiskPartitionByVolumeId(const std::string& volumnId);
    bool updateInstanceStatus(const std::string& instanceId, const std::string& status);
    bool deleteInstance(const std::string& identifier);
    
    // Export audit operations
    bool createExporAudit(ExporAudit& audit);
    std::unique_ptr<ExporAudit> getExporAudit(const std::string& auditId);
    std::unique_ptr<ExporAudit> getExporAuditByApplyCode(const std::string& applyCode);
    std::vector<ExporAudit> getExporAudits(const std::string& instanceCode = "", int applyType = -1);
    bool updateExporAuditStatus(const std::string& auditId, const std::string& status);
    bool updateExporAuditApplyInfo(const std::string& auditId, const std::string& applyCode, int applyType);
    bool updateExporAuditFileItems(const std::string& auditId, const std::vector<ExportFileItem>& items);
    std::vector<ExporAudit> getPendingExporAudits(const std::string& domainPubKey = "");
    
    // Message operations
    bool addMessage(const Message& message);
    std::vector<Message> getMessages(const std::string& recipient, const std::string& filter = "all");
    std::unique_ptr<Message> getMessage(const std::string& messageId);
    std::unique_ptr<Message> getMessageByCode(const std::string& recipient, const std::string& messageCode);
    bool markMessageAsRead(const std::string& messageId);
    int markAllMessagesAsRead(const std::string& recipient);
    bool deleteMessage(const std::string& messageId);
    int getUnreadCount(const std::string& recipient);

    // Audit operations - get pending items for domain creators
    std::vector<DomainInstance> getPendingInstances(const std::string& creatorUsername);
    std::vector<ExporAudit> getPendingApplyAuditsForCreator(const std::string& creatorUsername,
                                                            int applyType = -1);
    
    // Sync state operations
    std::string getSyncState(const std::string& key);
    bool setSyncState(const std::string& key, const std::string& value);
    std::string getDeviceId();
    int64_t getLastSyncSeq(const std::string& account);
    bool setLastSyncSeq(const std::string& account, int64_t seq);
    
    // Object version operations
    int64_t getObjectVersion(const std::string& entityType, const std::string& entityId);
    bool setObjectVersion(const std::string& entityType, const std::string& entityId, int64_t version);
    
    // Outbox operations
    std::string enqueueMutation(const std::string& account, const std::string& entityType,
                                const std::string& entityId, const std::string& op,
                                const std::string& payload);
    std::vector<SyncOutboxEntry> getPendingMutations(const std::string& account, int limit = 50);
    bool removeMutation(const std::string& mutationId);
    bool markMutationFailed(const std::string& mutationId);

    // Debug utilities
    bool getTableData(const std::string& table,
                      std::vector<std::string>& columns,
                      std::vector<std::vector<std::string>>& rows);
    bool listTables(std::vector<std::string>& tables);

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
