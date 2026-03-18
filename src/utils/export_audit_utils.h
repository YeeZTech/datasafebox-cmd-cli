#ifndef DATASAFEBOX_CMD_CLI_SRC_UTILS_EXPORT_AUDIT_UTILS_H_
#define DATASAFEBOX_CMD_CLI_SRC_UTILS_EXPORT_AUDIT_UTILS_H_

#include <string>
#include <vector>

#include "db/database.h"

namespace export_audit_utils {

inline bool IsNullLiteral(const std::string& value) { return value == "null"; }

inline std::string FileStatusFromBackend(int is_approved) {
  switch (is_approved) {
    case 0:
      return "待审核";
    case 1:
      return "已授权";
    case 2:
      return "已拒绝";
    default:
      return "待审核";
  }
}

inline std::string NormalizeFileStatus(const std::string& status) {
  if (status.empty() || IsNullLiteral(status)) {
    return "待审核";
  }
  return status;
}

inline bool IsPendingFileStatus(const std::string& status) {
  return NormalizeFileStatus(status) == "待审核";
}

inline bool EnsurePendingFileStatuses(std::vector<FileItem>& items) {
  bool changed = false;
  for (auto& item : items) {
    std::string normalized_status = NormalizeFileStatus(item.status);
    if (item.status != normalized_status) {
      item.status = normalized_status;
      changed = true;
    }
  }
  return changed;
}

inline std::string AggregateApplyStatus(const std::vector<FileItem>& items) {
  if (items.empty()) {
    return "待审核";
  }

  bool has_rejected = false;
  bool has_authorized = false;
  for (const auto& item : items) {
    std::string status = NormalizeFileStatus(item.status);
    if (status == "待审核") {
      return "待审核";
    }
    if (status == "已拒绝") {
      has_rejected = true;
    } else if (status == "已授权") {
      has_authorized = true;
    } else {
      return "待审核";
    }
  }

  if (has_rejected) {
    return "已拒绝";
  }
  if (has_authorized) {
    return "已授权";
  }
  return "待审核";
}

template <typename BackendFileItem>
inline bool MergeBackendFileStatuses(std::vector<FileItem>& local_items,
                                     const std::vector<BackendFileItem>& backend_items) {
  bool changed = false;
  if (EnsurePendingFileStatuses(local_items)) {
    changed = true;
  }

  for (const auto& backend_item : backend_items) {
    if (backend_item.file_code.empty()) {
      continue;
    }
    for (auto& local_item : local_items) {
      if (local_item.file_code != backend_item.file_code) {
        continue;
      }

      std::string next_status = FileStatusFromBackend(backend_item.is_approved);
      if (local_item.status != next_status) {
        local_item.status = next_status;
        changed = true;
      }
      if (!backend_item.approve_sign.empty() && !IsNullLiteral(backend_item.approve_sign) &&
          local_item.approve_sig != backend_item.approve_sign) {
        local_item.approve_sig = backend_item.approve_sign;
        changed = true;
      }
      break;
    }
  }

  return changed;
}

}  // namespace export_audit_utils

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_EXPORT_AUDIT_UTILS_H_
