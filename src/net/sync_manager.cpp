#include "sync_manager.h"

#include <iostream>

#include "api_client.h"
#include "utils/json_helper.h"

SyncManager& SyncManager::GetInstance() {
  static SyncManager instance;
  return instance;
}

SyncManager::SyncManager() : sync_in_progress_(false), apply_change_callback_(nullptr) {}

void SyncManager::SetAccount(const std::string& account) {
  account_ = account;
  // Try to restore session token from database
  if (!account.empty()) {
    std::string key = "session_token_" + account;
    session_token_ = Database::GetInstance().GetSyncState(key);
  }
}

std::string SyncManager::GetAccount() const { return account_; }

std::string SyncManager::EnqueueMutation(const std::string& entity_type,
                                         const std::string& entity_id, const std::string& op,
                                         const std::string& payload) {
  if (account_.empty()) {
    return "";
  }

  std::string mutation_id =
      Database::GetInstance().EnqueueMutation(account_, entity_type, entity_id, op, payload);

  return mutation_id;
}

bool SyncManager::StartSync() {
  if (sync_in_progress_) {
    return false;
  }

  if (account_.empty()) {
    return false;
  }

  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    return false;
  }

  sync_in_progress_ = true;

  // Create session if needed
  if (session_token_.empty()) {
    if (!CreateSession()) {
      sync_in_progress_ = false;
      return false;
    }
  }

  // Push pending mutations
  if (!PushPendingMutations()) {
    // Continue to pull even if push fails
  }

  // Pull remote changes
  PullRemoteChanges();

  sync_in_progress_ = false;
  return true;
}

bool SyncManager::IsSyncInProgress() const { return sync_in_progress_; }

std::string SyncManager::GetSessionToken() const { return session_token_; }

void SyncManager::SetApplyChangeCallback(ApplyChangeCallback callback) {
  apply_change_callback_ = callback;
}

bool SyncManager::CreateSession() {
  auto& api = api_client::Client::Instance();
  auto& db = Database::GetInstance();

  std::string device_id = db.GetDeviceId();
  auto result = api.CreateSyncSession(account_, device_id);

  if (!result.ok) {
    std::cerr << "Failed to create sync session: " << result.error << std::endl;
    return false;
  }

  session_token_ = result.session_token;
  if (!session_token_.empty()) {
    std::string key = "session_token_" + account_;
    db.SetSyncState(key, session_token_);
  }

  return true;
}

bool SyncManager::PushPendingMutations() {
  auto& api = api_client::Client::Instance();
  auto& db = Database::GetInstance();

  while (true) {
    auto pending = db.GetPendingMutations(account_, 50);
    if (pending.empty()) {
      break;
    }

    std::string device_id = db.GetDeviceId();
    auto result = api.SyncPush(account_, device_id, session_token_, pending);

    if (!result.ok) {
      std::cerr << "Sync push failed: " << result.error << std::endl;
      return false;
    }

    // Process results
    for (const auto& r : result.results) {
      auto status_it = r.find("status");
      auto mutation_id_it = r.find("mutationId");
      auto entity_type_it = r.find("entityType");
      auto entity_id_it = r.find("entityId");
      auto new_version_it = r.find("newVersion");

      std::string status = status_it != r.end() ? status_it->second : "";
      std::string mutation_id = mutation_id_it != r.end() ? mutation_id_it->second : "";
      std::string entity_type = entity_type_it != r.end() ? entity_type_it->second : "";
      std::string entity_id = entity_id_it != r.end() ? entity_id_it->second : "";
      int64_t new_version = 0;
      if (new_version_it != r.end()) {
        try {
          new_version = std::stoll(new_version_it->second);
        } catch (...) {
        }
      }

      if (status == "applied") {
        if (!entity_type.empty() && !entity_id.empty()) {
          db.SetObjectVersion(entity_type, entity_id, new_version);
        }
        db.RemoveMutation(mutation_id);
      } else if (status == "conflict") {
        // Handle conflict - apply server's version
        auto server_payload_it = r.find("serverPayload");
        if (server_payload_it != r.end() && !server_payload_it->second.empty()) {
          auto payload_obj = json_helper::ParseJsonObject(server_payload_it->second);
          if (apply_change_callback_) {
            apply_change_callback_(entity_type, entity_id, "upsert", payload_obj);
          }
          if (!entity_id.empty()) {
            db.SetObjectVersion(entity_type, entity_id, new_version);
          }
        }
        db.RemoveMutation(mutation_id);
      } else if (status == "rejected") {
        db.MarkMutationFailed(mutation_id);
      }
    }

    if (result.latest_seq > 0) {
      db.SetLastSyncSeq(account_, result.latest_seq);
    }
  }

  return true;
}

bool SyncManager::PullRemoteChanges() {
  auto& api = api_client::Client::Instance();
  auto& db = Database::GetInstance();

  std::string device_id = db.GetDeviceId();
  int64_t since_seq = db.GetLastSyncSeq(account_);

  auto result = api.SyncPull(account_, device_id, session_token_, since_seq, 500);

  if (!result.ok) {
    std::cerr << "Sync pull failed: " << result.error << std::endl;
    return false;
  }

  // Apply changes
  for (const auto& change : result.changes) {
    ApplyRemoteChange(change);
  }

  if (result.latest_seq > 0) {
    db.SetLastSyncSeq(account_, result.latest_seq);
  }

  return true;
}

void SyncManager::ApplyRemoteChange(const std::map<std::string, std::string>& change) {
  auto entity_type_it = change.find("entityType");
  auto entity_id_it = change.find("entityId");
  auto op_it = change.find("op");
  auto version_it = change.find("version");
  auto payload_it = change.find("payload");

  std::string entity_type = entity_type_it != change.end() ? entity_type_it->second : "";
  std::string entity_id = entity_id_it != change.end() ? entity_id_it->second : "";
  std::string op = op_it != change.end() ? op_it->second : "upsert";
  int64_t version = 0;
  if (version_it != change.end()) {
    try {
      version = std::stoll(version_it->second);
    } catch (...) {
    }
  }

  // Parse payload
  std::map<std::string, std::string> payload_obj;
  if (payload_it != change.end() && !payload_it->second.empty()) {
    payload_obj = json_helper::ParseJsonObject(payload_it->second);
  }

  // Apply the change through callback
  if (apply_change_callback_) {
    apply_change_callback_(entity_type, entity_id, op, payload_obj);
  }

  // Update version
  auto& db = Database::GetInstance();
  if (!entity_type.empty() && !entity_id.empty()) {
    if (op == "delete") {
      db.SetObjectVersion(entity_type, entity_id, 0);
    } else if (version > 0) {
      db.SetObjectVersion(entity_type, entity_id, version);
    }
  }
}
