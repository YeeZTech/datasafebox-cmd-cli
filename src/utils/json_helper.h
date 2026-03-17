#ifndef DATASAFEBOX_CMD_CLI_SRC_UTILS_JSON_HELPER_H_
#define DATASAFEBOX_CMD_CLI_SRC_UTILS_JSON_HELPER_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "db/database.h"

namespace json_helper {
std::string VectorToJsonArray(const std::vector<std::string>& vec);
std::vector<std::string> JsonArrayToVector(const std::string& json);

std::string FileItemsToJsonArray(const std::vector<ExportFileItem>& items);
std::vector<ExportFileItem> JsonArrayToFileItems(const std::string& json);

std::vector<std::string> ParseWhitelistFromExtra(const std::string& extra);

// Helper functions
std::string EscapeJsonString(const std::string& str);
std::string UnescapeJsonString(const std::string& str);

// Parse simple JSON object to map
std::map<std::string, std::string> ParseJsonObject(const std::string& json);

// Parse JSON array of objects
std::vector<std::map<std::string, std::string>> ParseJsonArray(const std::string& json);

// Generate timestamp
std::string GenerateTimestamp();
std::string GenerateId(const std::string& prefix = "");
}  // namespace json_helper

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_JSON_HELPER_H_
