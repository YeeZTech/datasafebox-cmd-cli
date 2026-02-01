#ifndef JSON_HELPER_H
#define JSON_HELPER_H

#include <string>
#include <vector>
#include <map>
#include <memory>

#include "db/Database.h"

namespace JsonHelper {
    std::string vectorToJsonArray(const std::vector<std::string>& vec);
    std::vector<std::string> jsonArrayToVector(const std::string& json);

    std::string fileItemsToJsonArray(const std::vector<ExportFileItem>& items);
    std::vector<ExportFileItem> jsonArrayToFileItems(const std::string& json);
    
    std::vector<std::string> parseWhitelistFromExtra(const std::string& extra);
    
    // Helper functions
    std::string escapeJsonString(const std::string& str);
    std::string unescapeJsonString(const std::string& str);
    
    // Parse simple JSON object to map
    std::map<std::string, std::string> parseJsonObject(const std::string& json);
    
    // Parse JSON array of objects
    std::vector<std::map<std::string, std::string>> parseJsonArray(const std::string& json);
    
    // Generate timestamp
    std::string generateTimestamp();
    std::string generateId(const std::string& prefix = "");
}

#endif // JSON_HELPER_H
