#include "DatabasePath.h"
#include <functional>
#include <sstream>
#include <iomanip>
#include <sys/stat.h>
#include <cstdint>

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
    // Real MD5 to match Qt's QCryptographicHash::Md5 output
    uint32_t leftRotate(uint32_t x, uint32_t c) {
        return (x << c) | (x >> (32 - c));
    }

    std::string computeMd5Hash(const std::string& input) {
        // Constants per RFC 1321
        uint32_t h0 = 0x67452301;
        uint32_t h1 = 0xefcdab89;
        uint32_t h2 = 0x98badcfe;
        uint32_t h3 = 0x10325476;

        // Pre-processing
        std::vector<uint8_t> msg(input.begin(), input.end());
        msg.push_back(0x80);
        while ((msg.size() % 64) != 56) {
            msg.push_back(0x00);
        }
        uint64_t bitLen = static_cast<uint64_t>(input.size()) * 8;
        for (int i = 0; i < 8; ++i) {
            msg.push_back(static_cast<uint8_t>(bitLen >> (8 * i)));
        }

        static const uint32_t K[] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
            0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
        };

        static const uint32_t s[] = {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
            5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
            6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
        };

        for (size_t offset = 0; offset < msg.size(); offset += 64) {
            uint32_t w[16];
            for (int i = 0; i < 16; ++i) {
                w[i] = (msg[offset + i * 4]) |
                       (msg[offset + i * 4 + 1] << 8) |
                       (msg[offset + i * 4 + 2] << 16) |
                       (msg[offset + i * 4 + 3] << 24);
            }

            uint32_t a = h0;
            uint32_t b = h1;
            uint32_t c = h2;
            uint32_t d = h3;

            for (int i = 0; i < 64; ++i) {
                uint32_t f, g;
                if (i < 16) {
                    f = (b & c) | ((~b) & d);
                    g = i;
                } else if (i < 32) {
                    f = (d & b) | ((~d) & c);
                    g = (5 * i + 1) % 16;
                } else if (i < 48) {
                    f = b ^ c ^ d;
                    g = (3 * i + 5) % 16;
                } else {
                    f = c ^ (b | (~d));
                    g = (7 * i) % 16;
                }
                uint32_t tmp = d;
                d = c;
                c = b;
                b = b + leftRotate(a + f + K[i] + w[g], s[i]);
                a = tmp;
            }

            h0 += a;
            h1 += b;
            h2 += c;
            h3 += d;
        }

        std::ostringstream oss;
        auto appendHex = [&oss](uint32_t v) {
            for (int i = 0; i < 4; ++i) {
                uint8_t byte = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
                oss << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(byte);
            }
        };
        appendHex(h0);
        appendHex(h1);
        appendHex(h2);
        appendHex(h3);
        return oss.str();
    }

    std::string getHomeDir() {
#ifdef PLATFORM_WINDOWS
        char path[MAX_PATH];
        // Qt Quick LocalStorage uses QStandardPaths::AppDataLocation on Windows
        // which resolves to the roaming AppData directory (CSIDL_APPDATA).
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, path))) {
            return std::string(path);
        }
        // Fallback
        const char* userProfile = getenv("APPDATA");
        if (userProfile) return std::string(userProfile);
        userProfile = getenv("LOCALAPPDATA");
        if (userProfile) return std::string(userProfile);
        userProfile = getenv("USERPROFILE");
        if (userProfile) return std::string(userProfile) + "\\AppData\\Roaming";
        return "C:\\Users\\Default\\AppData\\Roaming";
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

std::string getDatabaseInfoPath() {
    std::string dbName = "SecurityDomainsDB";
    std::string hash = computeMd5Hash(dbName);
    return getDatabaseDir() + pathSeparator() + hash + ".ini";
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
