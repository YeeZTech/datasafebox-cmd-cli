#ifndef API_CLIENT_H
#define API_CLIENT_H

#include <string>
#include <map>
#include <vector>

#include "db/Database.h"

namespace ApiClient {

class Client {
public:
    static Client& instance();

    bool enabled() const;
    const std::string& baseUrl() const;

    struct DomainCreateResult {
        bool ok;
        std::string error;
        std::string domainCode;
    };

    struct DomainListItem {
        std::string domainCode;
        std::string domainName;
        std::string domainPubKey;
        int domainStatus = -1;
        int auditCount = 0;
    };

    struct DomainListResult {
        bool ok;
        std::string error;
        std::vector<DomainListItem> domains;
    };

    struct DomainDetailResult {
        bool ok = false;
        std::string error;
        std::string domainCode;
        std::string domainName;
        std::string domainPubKey;
        int domainStatus = -1;
        std::string remarks;
        std::string userName;
        int payType = 0;
        std::string createTime;
        std::vector<VisibleUser> visibleUsers;
    };

    struct ApplyFile {
        std::string fileCode;
        std::string fileName;
        std::string filePath;
        std::string fileHash;
        long long fileSize = 0;
    };

    struct InstanceCreateResult {
        bool ok;
        std::string error;
        std::string instanceCode;
        std::vector<ApplyFile> fileList;
    };
    
    struct InstanceApplyCreateResult {
        bool ok;
        std::string error;
        std::string applyCode;
        std::vector<ApplyFile> fileList;
    };

    struct InstanceApplyAuditListItem {
        std::string applyCode;
        std::string instanceCode;
        std::string instanceName;
        std::string authUserName;
        std::string userDisplayName;
        std::string fileCode;
        std::string fileName;
        long long fileSize = 0;
        int isApproved = 0;
        std::string applyTime;
    };

    struct InstanceApplyAuditListResult {
        bool ok = false;
        std::string error;
        std::vector<InstanceApplyAuditListItem> items;
    };

    struct InstanceApplyFileListItem {
        std::string applyCode;
        std::string fileCode;
        std::string fileName;
        std::string fileHash;
        long long fileSize = 0;
        int isApproved = 0;
        std::string approveSign;
        std::string approveTime;
        std::string rejectReason;
    };

    struct InstanceApplyFileListResult {
        bool ok = false;
        std::string error;
        std::vector<InstanceApplyFileListItem> items;
    };

    struct InstanceListItem {
        std::string instanceCode;
        std::string instanceName;
        std::string domainCode;
        std::string domainName;
        std::string userDisplayName;
        std::string authUserName;
        int instanceStatus = -1;
        long long volumnSize = 0;
        std::string createTime;
    };

    struct InstanceListResult {
        bool ok;
        std::string error;
        std::vector<InstanceListItem> instances;
    };

    struct InstanceDetailResult {
        bool ok = false;
        std::string error;
        int resultCode = 0;
        std::string resultDesc;
        InstanceListItem instance;
        std::string extra;
        int totalRunTime = 0;
    };

    DomainCreateResult createDomain(const Domain& domain, const std::vector<VisibleUser>& users, const std::string& token);
    DomainListResult listDomains(const std::string& token, int pageNo = 1, int pageSize = -1, int creatorType = 0);
    DomainDetailResult detailDomainInfo(const std::string& token, const std::string& domainCode, long long version = 1);
    bool detailDomain(const std::string& token, const std::string& domainCode, long long version = 1);
    bool disableDomain(const std::string& token, const std::string& domainCode);
    bool updateDomainVisibleUsers(const std::string& token, const std::string& domainCode,
                                  const std::vector<VisibleUser>& users);

    InstanceCreateResult createDomainInstance(const DomainInstance& instance, const std::vector<ApplyFile>& files,
                                              const std::string& token, const std::string& domainCode);
    InstanceListResult listDomainInstances(const std::string& token, const std::string& domainCode,
                                           int pageNo = 1, int pageSize = -1);
    InstanceListResult listAuditDomainInstances(const std::string& token,
                                                int pageNo = 1,
                                                int pageSize = -1,
                                                const std::string& domainCode = "");
    InstanceDetailResult detailDomainInstance(const std::string& token, const std::string& instanceCode);
    InstanceApplyAuditListResult listAuditInstanceApplies(const std::string& token,
                                                          int applyType,
                                                          int pageNo = 1,
                                                          int pageSize = -1,
                                                          const std::string& domainCode = "");
    InstanceApplyFileListResult listInstanceApplyFiles(const std::string& token,
                                                       const std::string& applyCode,
                                                       int pageNo = 1,
                                                       int pageSize = -1);
    InstanceApplyCreateResult createInstanceApply(int applyType, const std::string& applyReason,
                                                  const std::string& instanceCode,
                                                  const std::vector<ApplyFile>& files,
                                                  const std::string& token);
    bool deleteDomainInstance(const std::string& token, const std::string& instanceCode);
    bool runDomainInstance(const std::string& token, const std::string& instanceCode);
    bool approveInstance(const std::string& token, const std::string& instanceCode, int isApproved,
                         const std::string& encryptedDomainPriKey = "");
    bool approveInstanceApply(const std::string& token, const std::string& applyCode,
                              const std::string& fileCode, int isApproved,
                              const std::string& approveSign,
                              const std::string& rejectReason);
    bool listMessages(const std::string& token,
                      const std::string& recipient,
                      int pageNo = 1,
                      int pageSize = 10,
                      int isRead = -1,
                      int messageType = -1);

    // POST /message/update: update read/deleted status by messageCode.
    // Use -1 to omit a field (leave unchanged).
    bool updateMessage(const std::string& token,
                       const std::string& messageCode,
                       int isRead /* 0/1 or -1 */,
                       int isDeleted /* 0/1 or -1 */);
    
    // Sync API methods
    struct SyncSessionResult {
        bool ok;
        std::string sessionToken;
        std::string error;
    };
    
    struct SyncPushResult {
        bool ok;
        std::string error;
        std::vector<std::map<std::string, std::string>> results;
        int64_t latestSeq;
    };
    
    struct SyncPullResult {
        bool ok;
        std::string error;
        std::vector<std::map<std::string, std::string>> changes;
        int64_t latestSeq;
    };

    struct UserLoginResult {
        bool ok;
        std::string token;
        std::string refreshToken;
        std::string error;
    };

    struct UserInfo {
        std::string authUserId;
        std::string userName;
        std::string authUserName;
        std::string userDisplayName;
        std::string phone;
        std::string email;
        std::string avatar;
        std::string lastLoginTime;
        bool isSetPassword = false;
    };

    struct UserInfoResult {
        bool ok;
        UserInfo info;
        std::string error;
    };

    struct UserSearchInfo {
        bool exist = false;
        std::string authUserId;
        std::string authUserName;
        std::string userDisplayName;
    };

    struct UserSearchResult {
        bool ok;
        UserSearchInfo info;
        std::string error;
    };

    SyncSessionResult createSyncSession(const std::string& account, const std::string& deviceId);
    SyncPushResult syncPush(const std::string& account, const std::string& deviceId,
                            const std::string& sessionToken,
                            const std::vector<SyncOutboxEntry>& mutations);
    SyncPullResult syncPull(const std::string& account, const std::string& deviceId,
                            const std::string& sessionToken, int64_t sinceSeq, int limit = 500);

    UserLoginResult userLogin(const std::string& code);
    UserInfoResult userInfo(const std::string& token);
    UserSearchResult userSearch(const std::string& token, const std::string& userName);
    bool userLogout(const std::string& token);

private:
    Client();

    struct ApiResponse {
        bool ok = false;
        long httpCode = 0;
        std::string body;
        std::string error;
    };

    ApiResponse request(const std::string& method,
                        const std::string& endpoint,
                        const std::string& body = "",
                        const std::vector<std::pair<std::string, std::string>>& query = {});
    ApiResponse requestWithHeaders(const std::string& method,
                                   const std::string& endpoint,
                                   const std::string& body,
                                   const std::vector<std::pair<std::string, std::string>>& query,
                                   const std::vector<std::pair<std::string, std::string>>& headers,
                                   const std::string& contentType);
    bool isResponseSuccess(const ApiResponse& response) const;
    std::string buildUrl(const std::string& endpoint,
                         const std::vector<std::pair<std::string, std::string>>& query,
                         void* curlHandle) const;
    std::string buildDomainInstanceJson(const DomainInstance& instance) const;

    std::string m_baseUrl;
    bool m_enabled;
};

} // namespace ApiClient

#endif // API_CLIENT_H
