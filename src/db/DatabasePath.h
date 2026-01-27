#ifndef DATABASE_PATH_H
#define DATABASE_PATH_H

#include <string>

namespace DatabasePath {
    // Get the application data directory path (matches Qt client's QStandardPaths::AppLocalDataLocation)
    // Windows: %LOCALAPPDATA%/yeeztech/datasafebox-client/
    // Linux: ~/.local/share/yeeztech/datasafebox-client/
    // macOS: ~/Library/Application Support/yeeztech/datasafebox-client/
    std::string getAppDataPath();
    
    // Get the database directory path (matches Qt LocalStorage path)
    // Appends: QML/OfflineStorage/Databases/
    std::string getDatabaseDir();
    
    // Get the full database file path
    // The database name hash is computed the same way Qt LocalStorage does
    std::string getDatabasePath();

    // Get the LocalStorage metadata (.ini) path next to the sqlite file
    std::string getDatabaseInfoPath();
    
    // Ensure all directories in path exist
    bool ensureDirectoryExists(const std::string& path);
    
    // Get config file path (~/.dv/config.yaml or %LOCALAPPDATA%/dv/config.yaml)
    std::string getConfigPath();
    
    // Get session file path for storing current login
    std::string getSessionPath();
}

#endif // DATABASE_PATH_H
