#include "Utils.h"
#include <algorithm>
#include <sstream>
#include <ctime>
#include <iomanip>
#include <random>
#include <chrono>
#include <sys/stat.h>
#include <iostream>
#include <fstream>
#include <openssl/sha.h>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <conio.h>
#else
#include <dirent.h>
#include <limits.h>
#if defined(__linux__)
#include <fcntl.h>
#include <linux/fs.h>
#include <mntent.h>
#include <sys/ioctl.h>
#endif
#include <unistd.h>
#include <termios.h>
#include <sys/statvfs.h>
#endif

namespace Utils {
namespace {
#ifdef _WIN32
std::wstring utf8ToWide(const std::string& input) {
    if (input.empty()) return std::wstring();
    int needed = MultiByteToWideChar(CP_UTF8, 0, input.c_str(), -1, nullptr, 0);
    if (needed <= 0) return std::wstring();
    std::wstring output(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, input.c_str(), -1, output.data(), needed);
    return output;
}

std::string wideToUtf8(const std::wstring& input) {
    if (input.empty()) return std::string();
    int needed = WideCharToMultiByte(CP_UTF8, 0, input.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return std::string();
    std::string output(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.c_str(), -1, output.data(), needed, nullptr, nullptr);
    return output;
}
#endif

#ifndef _WIN32
bool pathHasMountPrefix(const std::string& path, const std::string& mountPoint) {
    if (mountPoint.empty()) return false;
    if (mountPoint == "/") return !path.empty() && path[0] == '/';
    if (path == mountPoint) return true;
    if (path.size() <= mountPoint.size()) return false;
    return path.compare(0, mountPoint.size(), mountPoint) == 0 && path[mountPoint.size()] == '/';
}

bool resolvePath(const std::string& input, std::string& out) {
    char resolved[PATH_MAX] = {0};
    if (!realpath(input.c_str(), resolved)) return false;
    out = resolved;
    return true;
}

#if defined(__linux__)
bool getMountSourceForPath(const std::string& path, std::string& sourceOut) {
    FILE* fp = setmntent("/proc/self/mounts", "r");
    if (!fp) return false;

    std::string bestMount;
    std::string bestSource;
    struct mntent* ent = nullptr;
    while ((ent = getmntent(fp)) != nullptr) {
        if (!ent->mnt_dir || !ent->mnt_fsname) continue;
        std::string mountPoint = ent->mnt_dir;
        if (!pathHasMountPrefix(path, mountPoint)) continue;
        if (mountPoint.size() > bestMount.size()) {
            bestMount = mountPoint;
            bestSource = ent->mnt_fsname;
        }
    }
    endmntent(fp);

    if (bestSource.empty()) return false;
    sourceOut = bestSource;
    return true;
}

bool blockDeviceSizeFromPath(const std::string& devicePath, unsigned long long& sizeOut) {
    sizeOut = 0;
    if (devicePath.empty()) return false;

    std::string resolvedDevice;
    if (!resolvePath(devicePath, resolvedDevice)) {
        resolvedDevice = devicePath;
    }

    int fd = open(resolvedDevice.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;

    unsigned long long bytes = 0;
    int rc = ioctl(fd, BLKGETSIZE64, &bytes);
    close(fd);
    if (rc != 0 || bytes == 0) return false;

    sizeOut = bytes;
    return true;
}

std::string uuidFromDevicePath(const std::string& devicePath) {
    std::string resolvedDevice;
    if (!resolvePath(devicePath, resolvedDevice)) {
        resolvedDevice = devicePath;
    }

    DIR* dir = opendir("/dev/disk/by-uuid");
    if (!dir) return "";

    std::string foundUuid;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        const char* name = ent->d_name;
        if (!name || std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) {
            continue;
        }
        std::string linkPath = std::string("/dev/disk/by-uuid/") + name;
        std::string resolvedLink;
        if (!resolvePath(linkPath, resolvedLink)) continue;
        if (resolvedLink == resolvedDevice) {
            foundUuid = name;
            break;
        }
    }
    closedir(dir);
    return foundUuid;
}
#endif
#endif
} // namespace

std::string trim(const std::string& str) {
    size_t start = str.find_first_not_of(" \t\n\r");
    if (start == std::string::npos) return "";
    size_t end = str.find_last_not_of(" \t\n\r");
    return str.substr(start, end - start + 1);
}

std::vector<std::string> split(const std::string& str, char delimiter) {
    std::vector<std::string> tokens;
    std::stringstream ss(str);
    std::string token;
    while (std::getline(ss, token, delimiter)) {
        if (!token.empty()) {
            tokens.push_back(trim(token));
        }
    }
    return tokens;
}

std::string join(const std::vector<std::string>& vec, const std::string& delimiter) {
    std::string result;
    for (size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) result += delimiter;
        result += vec[i];
    }
    return result;
}

std::string toLower(const std::string& str) {
    std::string result = str;
    std::transform(result.begin(), result.end(), result.begin(), ::tolower);
    return result;
}

std::string generatePubKey() {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<> dis(0, 15);
    
    const char* hex = "0123456789abcdef";
    std::string key;
    key.reserve(64);
    for (int i = 0; i < 64; ++i) {
        key += hex[dis(gen)];
    }
    return key;
}

std::string generateDomainId() {
    auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now());
    auto ms = now.time_since_epoch().count();
    return "D" + std::to_string(ms);
}

std::string generateInstanceId() {
    auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now());
    auto ms = now.time_since_epoch().count();
    return "I" + std::to_string(ms);
}

std::string statusToDisplay(const std::string& status) {
    if (status == "running" || status == "0") return "运行中";
    if (status == "deactivated" || status == "closed" || status == "1") return "已关闭";
    if (status == "pending" || status == "2") return "待审核";
    if (status == "rejected" || status == "3") return "已拒绝";
    if (status == "authorized" || status == "4") return "已授权";
    if (status == "finished" || status == "expired" || status == "5") return "已结束";
    return status;
}

std::string payerToDisplay(const std::string& payer) {
    if (payer == "creator") return "创建者";
    if (payer == "user") return "使用者";
    return payer;
}

std::string getCurrentTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()) % 1000;
    time_t sec = std::chrono::system_clock::to_time_t(now);
    struct tm* tm_info = localtime(&sec);
    
    std::stringstream ss;
    ss.imbue(std::locale::classic()); // avoid locale thousands separators
    ss << std::setfill('0')
       << (tm_info->tm_year + 1900) << "-"
       << std::setw(2) << (tm_info->tm_mon + 1) << "-"
       << std::setw(2) << tm_info->tm_mday << " "
       << std::setw(2) << tm_info->tm_hour << ":"
       << std::setw(2) << tm_info->tm_min << ":"
       << std::setw(2) << tm_info->tm_sec << "."
       << std::setw(3) << ms.count();
    return ss.str();
}

std::string calculateExpiryDate(const std::string& createdAt, int durationMonths) {
    if (createdAt.empty() || durationMonths <= 0) return "";
    
    struct tm tm_info = {};
    // Parse format: YYYY-MM-DD HH:MM:SS
    if (sscanf(createdAt.c_str(), "%d-%d-%d %d:%d:%d",
               &tm_info.tm_year, &tm_info.tm_mon, &tm_info.tm_mday,
               &tm_info.tm_hour, &tm_info.tm_min, &tm_info.tm_sec) < 3) {
        return "";
    }
    
    tm_info.tm_year -= 1900;
    tm_info.tm_mon -= 1;
    
    // Add months
    tm_info.tm_mon += durationMonths;
    while (tm_info.tm_mon >= 12) {
        tm_info.tm_year++;
        tm_info.tm_mon -= 12;
    }
    
    // Normalize
    mktime(&tm_info);
    
    std::stringstream ss;
    ss.imbue(std::locale::classic()); // avoid locale thousands separators
    ss << std::setfill('0')
       << (tm_info.tm_year + 1900) << "-"
       << std::setw(2) << (tm_info.tm_mon + 1) << "-"
       << std::setw(2) << tm_info.tm_mday << " "
       << std::setw(2) << tm_info.tm_hour << ":"
       << std::setw(2) << tm_info.tm_min << ":"
       << std::setw(2) << tm_info.tm_sec;
    return ss.str();
}

bool fileExists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

long long getFileSize(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return -1;
    return static_cast<long long>(st.st_size);
}

std::string getFileName(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return path;
    return path.substr(pos + 1);
}

std::string getFileExtension(const std::string& path) {
    std::string filename = getFileName(path);
    size_t pos = filename.find_last_of('.');
    if (pos == std::string::npos) return "";
    return filename.substr(pos + 1);
}

std::string sha256File(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) return "";

    SHA256_CTX ctx;
    SHA256_Init(&ctx);

    char buffer[8192];
    while (file.good()) {
        file.read(buffer, sizeof(buffer));
        std::streamsize count = file.gcount();
        if (count > 0) {
            SHA256_Update(&ctx, buffer, static_cast<size_t>(count));
        }
    }

    unsigned char hash[SHA256_DIGEST_LENGTH];
    SHA256_Final(hash, &ctx);

    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (int i = 0; i < SHA256_DIGEST_LENGTH; ++i) {
        oss << std::setw(2) << static_cast<int>(hash[i]);
    }
    return oss.str();
}

bool getVolumeInfo(const std::string& path, std::string& volumeId, long long& sizeBytes) {
    volumeId.clear();
    sizeBytes = 0;
    if (path.empty()) return false;

#ifdef _WIN32
    std::string normalized = normalizePath(path);
    if (!normalized.empty() && normalized.back() != '\\') {
        normalized.push_back('\\');
    }
    std::wstring wpath = utf8ToWide(normalized);
    if (wpath.empty()) return false;

    WCHAR volumeName[MAX_PATH] = {0};
    if (!GetVolumeNameForVolumeMountPointW(wpath.c_str(), volumeName, MAX_PATH)) {
        return false;
    }
    ULARGE_INTEGER freeBytesAvail = {};
    ULARGE_INTEGER totalBytes = {};
    ULARGE_INTEGER totalFree = {};
    if (!GetDiskFreeSpaceExW(wpath.c_str(), &freeBytesAvail, &totalBytes, &totalFree)) {
        return false;
    }
    std::string vol = wideToUtf8(volumeName);
    const std::string prefix = "\\\\?\\Volume{";
    if (vol.rfind(prefix, 0) == 0) {
        size_t end = vol.find('}');
        if (end != std::string::npos && end > prefix.size()) {
            volumeId = vol.substr(prefix.size(), end - prefix.size());
        } else {
            volumeId = vol;
        }
    } else {
        volumeId = vol;
    }
    sizeBytes = static_cast<long long>(totalBytes.QuadPart);
    return true;
#else
    std::string normalized = normalizePath(path);
    std::string resolvedPath = normalized;
    (void)resolvePath(normalized, resolvedPath);

    struct statvfs fs = {};
    if (statvfs(resolvedPath.c_str(), &fs) != 0) {
        return false;
    }
    unsigned long long totalBytes = static_cast<unsigned long long>(fs.f_frsize) *
                                    static_cast<unsigned long long>(fs.f_blocks);
    volumeId = resolvedPath;

#if defined(__linux__)
    std::string mountSource;
    if (getMountSourceForPath(resolvedPath, mountSource) && !mountSource.empty()) {
        unsigned long long deviceBytes = 0;
        // /proc/mounts can directly expose UUID=<uuid>
        const std::string uuidPrefix = "UUID=";
        if (mountSource.rfind(uuidPrefix, 0) == 0 && mountSource.size() > uuidPrefix.size()) {
            std::string uuid = mountSource.substr(uuidPrefix.size());
            volumeId = uuid;
            std::string byUuidPath = "/dev/disk/by-uuid/" + uuid;
            if (blockDeviceSizeFromPath(byUuidPath, deviceBytes)) {
                totalBytes = deviceBytes;
            }
        } else if (mountSource.rfind("/dev/", 0) == 0) {
            std::string uuid = uuidFromDevicePath(mountSource);
            volumeId = uuid.empty() ? mountSource : uuid;
            if (blockDeviceSizeFromPath(mountSource, deviceBytes)) {
                totalBytes = deviceBytes;
            }
        } else {
            volumeId = mountSource;
        }
    }
#endif

    sizeBytes = static_cast<long long>(totalBytes);
    return true;
#endif
}

std::string normalizePath(const std::string& path) {
    std::string result = path;
#ifdef _WIN32
    std::replace(result.begin(), result.end(), '/', '\\');
#else
    std::replace(result.begin(), result.end(), '\\', '/');
#endif
    return result;
}

bool isAbsolutePath(const std::string& path) {
    if (path.empty()) return false;
#ifdef _WIN32
    return (path.length() >= 2 && path[1] == ':') || 
           (path.length() >= 2 && path[0] == '\\' && path[1] == '\\');
#else
    return path[0] == '/';
#endif
}

std::string readPassword(const std::string& prompt) {
    std::cout << prompt;
    std::cout.flush();
    
    std::string password;
    
#ifdef _WIN32
    char ch;
    while ((ch = _getch()) != '\r' && ch != '\n') {
        if (ch == 3) { // Ctrl+C
            std::cout << std::endl;
            std::exit(1);
        }
        if (ch == '\b' || ch == 127) {
            if (!password.empty()) {
                password.pop_back();
            }
        } else if (ch >= 32) {
            password += ch;
        }
    }
#else
    struct termios oldSettings, newSettings;
    tcgetattr(STDIN_FILENO, &oldSettings);
    newSettings = oldSettings;
    newSettings.c_lflag &= ~ECHO;
    tcsetattr(STDIN_FILENO, TCSANOW, &newSettings);
    
    std::getline(std::cin, password);
    
    tcsetattr(STDIN_FILENO, TCSANOW, &oldSettings);
#endif
    
    std::cout << std::endl;
    return password;
}

} // namespace Utils
