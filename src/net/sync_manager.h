#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_SYNC_MANAGER_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_SYNC_MANAGER_H_

#include <functional>
#include <string>

#include "db/database.h"

class SyncManager {
 public:
  static SyncManager& GetInstance();

  // Set current logged-in account
  void SetAccount(const std::string& account);
  std::string GetAccount() const;

  // Enqueue a mutation to the outbox
  std::string EnqueueMutation(const std::string& entity_type, const std::string& entity_id,
                              const std::string& op, const std::string& payload);

  // Start sync process (push pending mutations, then pull remote changes)
  bool StartSync();

  // Get sync status
  bool IsSyncInProgress() const;
  std::string GetSessionToken() const;

  // Callback for applying remote changes
  using ApplyChangeCallback =
      std::function<void(const std::string& entity_type, const std::string& entity_id,
                         const std::string& op, const std::map<std::string, std::string>& payload)>;
  void SetApplyChangeCallback(ApplyChangeCallback callback);

 private:
  SyncManager();
  ~SyncManager() = default;
  SyncManager(const SyncManager&) = delete;
  SyncManager& operator=(const SyncManager&) = delete;

  bool CreateSession();
  bool PushPendingMutations();
  bool PullRemoteChanges();
  void ApplyRemoteChange(const std::map<std::string, std::string>& change);

  std::string account_;
  std::string session_token_;
  bool sync_in_progress_;
  ApplyChangeCallback apply_change_callback_;
};

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_SYNC_MANAGER_H_
