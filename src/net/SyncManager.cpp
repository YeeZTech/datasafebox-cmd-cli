#include "SyncManager.h"
#include "ApiClient.h"
#include "../utils/JsonHelper.h"
#include <iostream>

SyncManager& SyncManager::getInstance() {
    static SyncManager instance;
    return instance;
}

SyncManager::SyncManager()
    : m_syncInProgress(false)
    , m_applyChangeCallback(nullptr)
{
}

void SyncManager::setAccount(const std::string& account) {
    m_account = account;
    // Try to restore session token from database
    if (!account.empty()) {
        std::string key = "session_token_" + account;
        m_sessionToken = Database::getInstance().getSyncState(key);
    }
}

std::string SyncManager::getAccount() const {
    return m_account;
}

std::string SyncManager::enqueueMutation(const std::string& entityType,
                                         const std::string& entityId,
                                         const std::string& op,
                                         const std::string& payload) {
    if (m_account.empty()) {
        return "";
    }
    
    std::string mutationId = Database::getInstance().enqueueMutation(
        m_account, entityType, entityId, op, payload);
    
    return mutationId;
}

bool SyncManager::startSync() {
    if (m_syncInProgress) {
        return false;
    }
    
    if (m_account.empty()) {
        return false;
    }
    
    auto& api = ApiClient::Client::instance();
    if (!api.enabled()) {
        return false;
    }
    
    m_syncInProgress = true;
    
    // Create session if needed
    if (m_sessionToken.empty()) {
        if (!createSession()) {
            m_syncInProgress = false;
            return false;
        }
    }
    
    // Push pending mutations
    if (!pushPendingMutations()) {
        // Continue to pull even if push fails
    }
    
    // Pull remote changes
    pullRemoteChanges();
    
    m_syncInProgress = false;
    return true;
}

bool SyncManager::isSyncInProgress() const {
    return m_syncInProgress;
}

std::string SyncManager::getSessionToken() const {
    return m_sessionToken;
}

void SyncManager::setApplyChangeCallback(ApplyChangeCallback callback) {
    m_applyChangeCallback = callback;
}

bool SyncManager::createSession() {
    auto& api = ApiClient::Client::instance();
    auto& db = Database::getInstance();
    
    std::string deviceId = db.getDeviceId();
    auto result = api.createSyncSession(m_account, deviceId);
    
    if (!result.ok) {
        std::cerr << "Failed to create sync session: " << result.error << std::endl;
        return false;
    }
    
    m_sessionToken = result.sessionToken;
    if (!m_sessionToken.empty()) {
        std::string key = "session_token_" + m_account;
        db.setSyncState(key, m_sessionToken);
    }
    
    return true;
}

bool SyncManager::pushPendingMutations() {
    auto& api = ApiClient::Client::instance();
    auto& db = Database::getInstance();
    
    while (true) {
        auto pending = db.getPendingMutations(m_account, 50);
        if (pending.empty()) {
            break;
        }
        
        std::string deviceId = db.getDeviceId();
        auto result = api.syncPush(m_account, deviceId, m_sessionToken, pending);
        
        if (!result.ok) {
            std::cerr << "Sync push failed: " << result.error << std::endl;
            return false;
        }
        
        // Process results
        for (const auto& r : result.results) {
            auto statusIt = r.find("status");
            auto mutationIdIt = r.find("mutationId");
            auto entityTypeIt = r.find("entityType");
            auto entityIdIt = r.find("entityId");
            auto newVersionIt = r.find("newVersion");
            
            std::string status = statusIt != r.end() ? statusIt->second : "";
            std::string mutationId = mutationIdIt != r.end() ? mutationIdIt->second : "";
            std::string entityType = entityTypeIt != r.end() ? entityTypeIt->second : "";
            std::string entityId = entityIdIt != r.end() ? entityIdIt->second : "";
            int64_t newVersion = 0;
            if (newVersionIt != r.end()) {
                try {
                    newVersion = std::stoll(newVersionIt->second);
                } catch (...) {}
            }
            
            if (status == "applied") {
                if (!entityType.empty() && !entityId.empty()) {
                    db.setObjectVersion(entityType, entityId, newVersion);
                }
                db.removeMutation(mutationId);
            } else if (status == "conflict") {
                // Handle conflict - apply server's version
                auto serverPayloadIt = r.find("serverPayload");
                if (serverPayloadIt != r.end() && !serverPayloadIt->second.empty()) {
                    auto payloadObj = JsonHelper::parseJsonObject(serverPayloadIt->second);
                    if (m_applyChangeCallback) {
                        m_applyChangeCallback(entityType, entityId, "upsert", payloadObj);
                    }
                    if (!entityId.empty()) {
                        db.setObjectVersion(entityType, entityId, newVersion);
                    }
                }
                db.removeMutation(mutationId);
            } else if (status == "rejected") {
                db.markMutationFailed(mutationId);
            }
        }
        
        if (result.latestSeq > 0) {
            db.setLastSyncSeq(m_account, result.latestSeq);
        }
    }
    
    return true;
}

bool SyncManager::pullRemoteChanges() {
    auto& api = ApiClient::Client::instance();
    auto& db = Database::getInstance();
    
    std::string deviceId = db.getDeviceId();
    int64_t sinceSeq = db.getLastSyncSeq(m_account);
    
    auto result = api.syncPull(m_account, deviceId, m_sessionToken, sinceSeq, 500);
    
    if (!result.ok) {
        std::cerr << "Sync pull failed: " << result.error << std::endl;
        return false;
    }
    
    // Apply changes
    for (const auto& change : result.changes) {
        applyRemoteChange(change);
    }
    
    if (result.latestSeq > 0) {
        db.setLastSyncSeq(m_account, result.latestSeq);
    }
    
    return true;
}

void SyncManager::applyRemoteChange(const std::map<std::string, std::string>& change) {
    auto entityTypeIt = change.find("entityType");
    auto entityIdIt = change.find("entityId");
    auto opIt = change.find("op");
    auto versionIt = change.find("version");
    auto payloadIt = change.find("payload");
    
    std::string entityType = entityTypeIt != change.end() ? entityTypeIt->second : "";
    std::string entityId = entityIdIt != change.end() ? entityIdIt->second : "";
    std::string op = opIt != change.end() ? opIt->second : "upsert";
    int64_t version = 0;
    if (versionIt != change.end()) {
        try {
            version = std::stoll(versionIt->second);
        } catch (...) {}
    }
    
    // Parse payload
    std::map<std::string, std::string> payloadObj;
    if (payloadIt != change.end() && !payloadIt->second.empty()) {
        payloadObj = JsonHelper::parseJsonObject(payloadIt->second);
    }
    
    // Apply the change through callback
    if (m_applyChangeCallback) {
        m_applyChangeCallback(entityType, entityId, op, payloadObj);
    }
    
    // Update version
    auto& db = Database::getInstance();
    if (!entityType.empty() && !entityId.empty()) {
        if (op == "delete") {
            db.setObjectVersion(entityType, entityId, 0);
        } else if (version > 0) {
            db.setObjectVersion(entityType, entityId, version);
        }
    }
}
