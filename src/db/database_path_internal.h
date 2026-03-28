#ifndef DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_PATH_INTERNAL_H_
#define DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_PATH_INTERNAL_H_

#include <string>

namespace database_path {
namespace internal {

std::string ReadSessionAuthUserId();
bool WriteSessionAuthUserId(const std::string& auth_user_id);
bool ClearSessionAuthUserId();

}  // namespace internal
}  // namespace database_path

#endif  // DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_PATH_INTERNAL_H_
