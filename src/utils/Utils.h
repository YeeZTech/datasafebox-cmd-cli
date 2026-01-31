#ifndef UTILS_H
#define UTILS_H

#include <string>
#include <vector>
#include <map>

namespace Utils {
    // String utilities
    std::string trim(const std::string& str);
    std::vector<std::string> split(const std::string& str, char delimiter);
    std::string join(const std::vector<std::string>& vec, const std::string& delimiter);
    std::string toLower(const std::string& str);
    
    // Generate public key (mock implementation for CLI)
    std::string generatePubKey();
    std::string generateDomainId();
    
    // Generate instance ID
    std::string generateInstanceId();
    
    // Status conversion
    std::string statusToDisplay(const std::string& status);
    std::string payerToDisplay(const std::string& payer);
    
    // Date/time utilities
    std::string getCurrentTimestamp();
    std::string calculateExpiryDate(const std::string& createdAt, int durationMonths);
    
    // File utilities
    bool fileExists(const std::string& path);
    long long getFileSize(const std::string& path);
    std::string getFileName(const std::string& path);
    std::string getFileExtension(const std::string& path);
    std::string sha256File(const std::string& path);
    bool getVolumeInfo(const std::string& path, std::string& volumeId, long long& sizeBytes);
    
    // Path utilities
    std::string normalizePath(const std::string& path);
    bool isAbsolutePath(const std::string& path);
    
    // Console input utilities
    std::string readPassword(const std::string& prompt);
}

#endif // UTILS_H
