#ifndef JSON_HELPER_H
#define JSON_HELPER_H

#include <string>
#include <vector>
#include <map>
#include <memory>

struct DomainDetail;

namespace JsonHelper {
    // Simple JSON parsing and generation (no external dependency)
    std::string domainDetailToJson(const DomainDetail& detail);
    std::unique_ptr<DomainDetail> jsonToDomainDetail(const std::string& json);
    
    std::string vectorToJsonArray(const std::vector<std::string>& vec);
    std::vector<std::string> jsonArrayToVector(const std::string& json);
    
    std::vector<std::string> parseWhitelistFromExtra(const std::string& extra);
    
    // Helper functions
    std::string escapeJsonString(const std::string& str);
    std::string unescapeJsonString(const std::string& str);
    
    // Parse simple JSON object to map
    std::map<std::string, std::string> parseJsonObject(const std::string& json);
    
    // Generate timestamp
    std::string generateTimestamp();
    std::string generateId(const std::string& prefix = "");
}

#endif // JSON_HELPER_H
