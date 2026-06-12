#ifndef DATASAFEBOX_CMD_CLI_SRC_SERVICES_AUDIT_FILE_ITEMS_H_
#define DATASAFEBOX_CMD_CLI_SRC_SERVICES_AUDIT_FILE_ITEMS_H_

#include <string>

#include "db/database.h"

// Lookup helpers over Audit.file_items.
namespace services {

// For whitelist applies (apply_type 1): the master item if marked, otherwise the first item.
const FileItem* GetWhitelistAuditMainItem(const Audit& audit);
FileItem* GetWhitelistAuditMainItem(Audit& audit);

const FileItem* FindAuditFileItemByCode(const Audit& audit, const std::string& file_code);
FileItem* FindAuditFileItemByCode(Audit& audit, const std::string& file_code);

}  // namespace services

#endif  // DATASAFEBOX_CMD_CLI_SRC_SERVICES_AUDIT_FILE_ITEMS_H_
