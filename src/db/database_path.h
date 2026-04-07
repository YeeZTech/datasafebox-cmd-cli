#ifndef DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_PATH_H_
#define DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_PATH_H_

#include <string>

namespace database_path {
// Get the application data directory path (matches the Linux Qt client's
// QStandardPaths::AppLocalDataLocation):
// ~/.local/share/yeeztech/datasafebox-client/
std::string GetAppDataPath();

// Get the database directory path (matches Qt LocalStorage path)
// Appends: <scope>/QML/OfflineStorage/Databases/
std::string GetDatabaseDir();

// Get the full database file path
// The database name hash is computed the same way Qt LocalStorage does
std::string GetDatabasePath();

// Get the LocalStorage metadata (.ini) path next to the sqlite file
std::string GetDatabaseInfoPath();

// Get the user-scoped database directory path.
std::string GetDatabaseDirForAuthUserId(const std::string& auth_user_id);

// Get the user-scoped full database file path.
std::string GetDatabasePathForAuthUserId(const std::string& auth_user_id);

// Get the user-scoped LocalStorage metadata (.ini) path.
std::string GetDatabaseInfoPathForAuthUserId(const std::string& auth_user_id);

// Ensure all directories in path exist
bool EnsureDirectoryExists(const std::string& path);

// Get config file path (~/.dv/config.yaml)
std::string GetConfigPath();

// Get session file path for storing current login
std::string GetSessionPath();

// Get Sentry SDK cache directory path.
std::string GetSentryCacheDir();
}  // namespace database_path

#endif  // DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_PATH_H_
