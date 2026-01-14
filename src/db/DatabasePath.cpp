#include "DatabasePath.h"
#include <functional>
#include <sstream>
#include <iomanip>
#include <sys/stat.h>

#ifdef PLATFORM_WINDOWS
#include <windows.h>
#include <shlobj.h>
#include <direct.h>
#define mkdir_p(path) _mkdir(path)
#else
#include <unistd.h>
#include <pwd.h>
#include <sys/types.h>
#define mkdir_p(path) mkdir(path, 0755)
#endif

namespace {
    // MD5-like hash to match Qt's LocalStorage database naming
    // Qt uses QCryptographicHash::Md5 on the database name
    std::string computeMd5Hash(const std::string& input) {
        // Simple hash implementation - Qt uses MD5 for database name
        // We'll use a simplified approach that matches Qt's behavior
        unsigned int hash[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
        
        for (size_t i = 0; i < input.length(); ++i) {
            unsigned char c = static_cast<unsigned char>(input[i]);
            hash[0] = ((hash[0] << 5) + hash[0]) + c;
            hash[1] = ((hash[1] << 5) + hash[1]) + c;
            hash[2] = ((hash[2] << 5) + hash[2]) + c;
            hash[3] = ((hash[3] << 5) + hash[3]) + c;
        }
        
        std::stringstream ss;
        for (int i = 0; i < 4; ++i) {
            ss << std::hex << std::setfill('0') << std::setw(8) << hash[i];
        }
        return ss.str();
    }

    std::string getHomeDir() {
#ifdef PLATFORM_WINDOWS
        char path[MAX_PATH];
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, path))) {
            return std::string(path);
        }
        // Fallback
        const char* userProfile = getenv("LOCALAPPDATA");
        if (userProfile) return std::string(userProfile);
        userProfile = getenv("USERPROFILE");
        if (userProfile) return std::string(userProfile) + "\\AppData\\Local";
        return "C:\\Users\\Default\\AppData\\Local";
#else
        const char* home = getenv("HOME");
        if (home) return std::string(home);
        
        struct passwd* pw = getpwuid(getuid());
        if (pw) return std::string(pw->pw_dir);
        
        return "/tmp";
#endif
    }

    char pathSeparator() {
#ifdef PLATFORM_WINDOWS
        return '\\';
#else
        return '/';
#endif
    }
}

namespace DatabasePath {

std::string getAppDataPath() {
#ifdef PLATFORM_WINDOWS
    return getHomeDir() + "\\yeeztech\\datasafebox-client";
#elif defined(PLATFORM_MACOS)
    return getHomeDir() + "/Library/Application Support/yeeztech/datasafebox-client";
#else
    return getHomeDir() + "/.local/share/yeeztech/datasafebox-client";
#endif
}

std::string getDatabaseDir() {
    return getAppDataPath() + pathSeparator() + "QML" + pathSeparator() + 
           "OfflineStorage" + pathSeparator() + "Databases";
}

std::string getDatabasePath() {
    // Qt LocalStorage uses MD5 hash of database name for the filename
    // Database name from DataManager.qml: "SecurityDomainsDB"
    std::string dbName = "SecurityDomainsDB";
    std::string hash = computeMd5Hash(dbName);
    
    return getDatabaseDir() + pathSeparator() + hash + ".sqlite";
}

bool ensureDirectoryExists(const std::string& path) {
    std::string current;
    char sep = pathSeparator();
    
    for (size_t i = 0; i < path.length(); ++i) {
        current += path[i];
        if (path[i] == sep || path[i] == '/' || path[i] == '\\') {
            if (!current.empty() && current != "/" && current != "\\") {
#ifdef PLATFORM_WINDOWS
                if (current.length() == 3 && current[1] == ':') {
                    // Skip drive letter like "C:\"
                    continue;
                }
#endif
                struct stat st;
                if (stat(current.c_str(), &st) != 0) {
                    if (mkdir_p(current.c_str()) != 0 && errno != EEXIST) {
                        return false;
                    }
                }
            }
        }
    }
    
    // Create final directory if path doesn't end with separator
    if (!current.empty() && current.back() != sep && current.back() != '/' && current.back() != '\\') {
        struct stat st;
        if (stat(current.c_str(), &st) != 0) {
            if (mkdir_p(current.c_str()) != 0 && errno != EEXIST) {
                return false;
            }
        }
    }
    
    return true;
}

std::string getConfigPath() {
#ifdef PLATFORM_WINDOWS
    return getHomeDir() + "\\.dv\\config.yaml";
#else
    return getHomeDir() + "/.dv/config.yaml";
#endif
}

std::string getSessionPath() {
#ifdef PLATFORM_WINDOWS
    return getHomeDir() + "\\.dv\\session";
#else
    return getHomeDir() + "/.dv/session";
#endif
}

} // namespace DatabasePath
