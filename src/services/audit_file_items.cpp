#include "services/audit_file_items.h"

namespace services {

const FileItem* GetWhitelistAuditMainItem(const Audit& audit) {
  if (audit.apply_type != 1 || audit.file_items.empty()) {
    return nullptr;
  }
  for (const auto& item : audit.file_items) {
    if (item.is_master == 1) {
      return &item;
    }
  }
  return &audit.file_items.front();
}

FileItem* GetWhitelistAuditMainItem(Audit& audit) {
  if (audit.apply_type != 1 || audit.file_items.empty()) {
    return nullptr;
  }
  for (auto& item : audit.file_items) {
    if (item.is_master == 1) {
      return &item;
    }
  }
  return &audit.file_items.front();
}

const FileItem* FindAuditFileItemByCode(const Audit& audit, const std::string& file_code) {
  if (file_code.empty()) {
    return nullptr;
  }
  for (const auto& item : audit.file_items) {
    if (item.file_code == file_code) {
      return &item;
    }
  }
  return nullptr;
}

FileItem* FindAuditFileItemByCode(Audit& audit, const std::string& file_code) {
  if (file_code.empty()) {
    return nullptr;
  }
  for (auto& item : audit.file_items) {
    if (item.file_code == file_code) {
      return &item;
    }
  }
  return nullptr;
}

}  // namespace services
