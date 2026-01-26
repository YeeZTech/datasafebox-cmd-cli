#ifndef SYNC_MANAGER_H
#define SYNC_MANAGER_H

#include <string>
#include <functional>
#include "../db/Database.h"

class SyncManager {
public:
    static SyncManager& getInstance();
    
    // Set current logged-in account
    void setAccount(const std::string& account);
    std::string getAccount() const;
    
    // Enqueue a mutation to the outbox
    std::string enqueueMutation(const std::string& entityType,
                                const std::string& entityId,
                                const std::string& op,
                                const std::string& payload);
    
    // Start sync process (push pending mutations, then pull remote changes)
    bool startSync();
    
    // Get sync status
    bool isSyncInProgress() const;
    std::string getSessionToken() const;
    
    // Callback for applying remote changes
    using ApplyChangeCallback = std::function<void(const std::string& entityType,
                                                   const std::string& entityId,
                                                   const std::string& op,
                                                   const std::map<std::string, std::string>& payload)>;
    void setApplyChangeCallback(ApplyChangeCallback callback);
    
private:
    SyncManager();
    ~SyncManager() = default;
    SyncManager(const SyncManager&) = delete;
    SyncManager& operator=(const SyncManager&) = delete;
    
    bool createSession();
    bool pushPendingMutations();
    bool pullRemoteChanges();
    void applyRemoteChange(const std::map<std::string, std::string>& change);
    
    std::string m_account;
    std::string m_sessionToken;
    bool m_syncInProgress;
    ApplyChangeCallback m_applyChangeCallback;
};

#endif // SYNC_MANAGER_H
