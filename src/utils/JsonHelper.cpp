#include "JsonHelper.h"
#include "db/Database.h"
#include <sstream>
#include <ctime>
#include <iomanip>
#include <random>
#include <algorithm>
#include <locale>
#include <chrono>

namespace JsonHelper {

std::string escapeJsonString(const std::string& str) {
    std::string result;
    for (char c : str) {
        switch (c) {
            case '"': result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            case '\b': result += "\\b"; break;
            case '\f': result += "\\f"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default: result += c;
        }
    }
    return result;
}

std::string unescapeJsonString(const std::string& str) {
    std::string result;
    bool escape = false;
    for (size_t i = 0; i < str.length(); ++i) {
        if (escape) {
            switch (str[i]) {
                case '"': result += '"'; break;
                case '\\': result += '\\'; break;
                case 'b': result += '\b'; break;
                case 'f': result += '\f'; break;
                case 'n': result += '\n'; break;
                case 'r': result += '\r'; break;
                case 't': result += '\t'; break;
                default: result += str[i];
            }
            escape = false;
        } else if (str[i] == '\\') {
            escape = true;
        } else {
            result += str[i];
        }
    }
    return result;
}

std::string vectorToJsonArray(const std::vector<std::string>& vec) {
    std::stringstream ss;
    ss << "[";
    for (size_t i = 0; i < vec.size(); ++i) {
        if (i > 0) ss << ",";
        ss << "\"" << escapeJsonString(vec[i]) << "\"";
    }
    ss << "]";
    return ss.str();
}

std::vector<std::string> jsonArrayToVector(const std::string& json) {
    std::vector<std::string> result;
    if (json.empty() || json[0] != '[') return result;
    
    bool inString = false;
    bool escape = false;
    std::string current;
    
    for (size_t i = 1; i < json.length(); ++i) {
        char c = json[i];
        
        if (escape) {
            current += c;
            escape = false;
            continue;
        }
        
        if (c == '\\') {
            escape = true;
            current += c;
            continue;
        }
        
        if (c == '"') {
            if (inString) {
                result.push_back(unescapeJsonString(current));
                current.clear();
            }
            inString = !inString;
            continue;
        }
        
        if (inString) {
            current += c;
        }
    }
    
    return result;
}

// Simple JSON string value extractor
static std::string extractJsonStringValue(const std::string& json, const std::string& key) {
    std::string searchKey = "\"" + key + "\":";
    size_t pos = json.find(searchKey);
    if (pos == std::string::npos) return "";
    
    pos += searchKey.length();
    while (pos < json.length() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    
    if (pos >= json.length() || json[pos] != '"') return "";
    ++pos;
    
    std::string result;
    bool escape = false;
    while (pos < json.length()) {
        char c = json[pos++];
        if (escape) {
            switch (c) {
                case '"': result += '"'; break;
                case '\\': result += '\\'; break;
                case 'n': result += '\n'; break;
                case 'r': result += '\r'; break;
                case 't': result += '\t'; break;
                default: result += c;
            }
            escape = false;
        } else if (c == '\\') {
            escape = true;
        } else if (c == '"') {
            break;
        } else {
            result += c;
        }
    }
    return result;
}

// Extract JSON array
static std::string extractJsonArray(const std::string& json, const std::string& key) {
    std::string searchKey = "\"" + key + "\":";
    size_t pos = json.find(searchKey);
    if (pos == std::string::npos) return "[]";
    
    pos += searchKey.length();
    while (pos < json.length() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;
    
    if (pos >= json.length() || json[pos] != '[') return "[]";
    
    int depth = 0;
    size_t start = pos;
    while (pos < json.length()) {
        if (json[pos] == '[') depth++;
        else if (json[pos] == ']') {
            depth--;
            if (depth == 0) {
                return json.substr(start, pos - start + 1);
            }
        }
        ++pos;
    }
    return "[]";
}

// Extract a nested JSON object starting at position
static std::string extractNestedObject(const std::string& json, size_t start) {
    if (start >= json.length() || json[start] != '{') return "{}";
    int depth = 0;
    size_t end = start;
    bool inString = false;
    bool escape = false;
    while (end < json.length()) {
        char c = json[end];
        if (escape) {
            escape = false;
        } else if (c == '\\') {
            escape = true;
        } else if (c == '"') {
            inString = !inString;
        } else if (!inString) {
            if (c == '{') depth++;
            else if (c == '}') {
                depth--;
                if (depth == 0) {
                    return json.substr(start, end - start + 1);
                }
            }
        }
        ++end;
    }
    return "{}";
}

// Extract a nested JSON array starting at position
static std::string extractNestedArray(const std::string& json, size_t start) {
    if (start >= json.length() || json[start] != '[') return "[]";
    int depth = 0;
    size_t end = start;
    bool inString = false;
    bool escape = false;
    while (end < json.length()) {
        char c = json[end];
        if (escape) {
            escape = false;
        } else if (c == '\\') {
            escape = true;
        } else if (c == '"') {
            inString = !inString;
        } else if (!inString) {
            if (c == '[') depth++;
            else if (c == ']') {
                depth--;
                if (depth == 0) {
                    return json.substr(start, end - start + 1);
                }
            }
        }
        ++end;
    }
    return "[]";
}

std::map<std::string, std::string> parseJsonObject(const std::string& json) {
    std::map<std::string, std::string> result;
    if (json.empty() || json[0] != '{') return result;
    
    size_t i = 1;
    while (i < json.length()) {
        // Skip whitespace
        while (i < json.length() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == ',')) ++i;
        if (i >= json.length() || json[i] == '}') break;
        
        // Parse key
        if (json[i] != '"') { ++i; continue; }
        ++i;
        std::string key;
        while (i < json.length() && json[i] != '"') {
            key += json[i++];
        }
        ++i; // skip closing quote
        
        // Skip colon
        while (i < json.length() && json[i] != ':') ++i;
        ++i;
        
        // Skip whitespace
        while (i < json.length() && (json[i] == ' ' || json[i] == '\t')) ++i;
        
        // Parse value
        if (i < json.length() && json[i] == '"') {
            ++i;
            std::string value;
            bool escape = false;
            while (i < json.length()) {
                if (escape) {
                    switch (json[i]) {
                        case '"': value += '"'; break;
                        case '\\': value += '\\'; break;
                        case 'n': value += '\n'; break;
                        default: value += json[i];
                    }
                    escape = false;
                } else if (json[i] == '\\') {
                    escape = true;
                } else if (json[i] == '"') {
                    break;
                } else {
                    value += json[i];
                }
                ++i;
            }
            ++i; // skip closing quote
            result[key] = value;
        } else if (i < json.length() && json[i] == '{') {
            std::string objStr = extractNestedObject(json, i);
            result[key] = objStr;
            i += objStr.length();
        } else if (i < json.length() && json[i] == '[') {
            std::string arrStr = extractNestedArray(json, i);
            result[key] = arrStr;
            i += arrStr.length();
        } else {
            // Non-string value (number, bool, null)
            std::string value;
            while (i < json.length() && json[i] != ',' && json[i] != '}') {
                if (json[i] != ' ' && json[i] != '\t' && json[i] != '\n') {
                    value += json[i];
                }
                ++i;
            }
            result[key] = value;
        }
    }
    return result;
}

std::vector<std::map<std::string, std::string>> parseJsonArray(const std::string& json) {
    std::vector<std::map<std::string, std::string>> result;
    if (json.empty() || json[0] != '[') return result;
    
    size_t i = 1;
    while (i < json.length()) {
        // Skip whitespace and commas
        while (i < json.length() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == ',')) ++i;
        if (i >= json.length() || json[i] == ']') break;
        
        // Look for object start
        if (json[i] == '{') {
            std::string objStr = extractNestedObject(json, i);
            result.push_back(parseJsonObject(objStr));
            i += objStr.length();
        } else {
            ++i;
        }
    }
    return result;
}

std::vector<std::string> parseWhitelistFromExtra(const std::string& extra) {
    std::vector<std::string> result;
    if (extra.empty()) return result;
    
    std::string whitelistArr = extractJsonArray(extra, "whitelist");
    return jsonArrayToVector(whitelistArr);
}

std::string generateTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()) % 1000;
    time_t sec = std::chrono::system_clock::to_time_t(now);
    struct tm* tm_info = localtime(&sec);
    
    std::stringstream ss;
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

std::string fileItemsToJsonArray(const std::vector<ExportFileItem>& items) {
    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) ss << ",";
        const auto& f = items[i];
        ss << "{"
           << "\"file_code\":\"" << escapeJsonString(f.fileCode) << "\","
           << "\"file_name\":\"" << escapeJsonString(f.fileName) << "\","
           << "\"file_path\":\"" << escapeJsonString(f.filePath) << "\","
           << "\"file_hash\":\"" << escapeJsonString(f.fileHash) << "\","
           << "\"approve_sig\":\"" << escapeJsonString(f.approveSig) << "\","
           << "\"file_size\":" << f.fileSize
           << "}";
    }
    ss << "]";
    return ss.str();
}

std::vector<ExportFileItem> jsonArrayToFileItems(const std::string& json) {
    std::vector<ExportFileItem> items;
    auto objs = parseJsonArray(json);
    for (const auto& obj : objs) {
        ExportFileItem item;
        auto pick = [&obj](const std::string& key, const std::string& alt) -> std::string {
            auto it = obj.find(key);
            if (it != obj.end()) return it->second;
            if (!alt.empty()) {
                it = obj.find(alt);
                if (it != obj.end()) return it->second;
            }
            return "";
        };
        item.fileName = pick("file_name", "fileName");
        item.filePath = pick("file_path", "filePath");
        item.fileHash = pick("file_hash", "fileHash");
        item.approveSig = pick("approve_sig", "approveSig");
        item.fileCode = pick("file_code", "fileCode");
        std::string sizeStr = pick("file_size", "fileSize");
        if (!sizeStr.empty()) {
            try { item.fileSize = std::stoll(sizeStr); } catch (...) {}
        }
        if (!item.filePath.empty() || !item.fileName.empty() || !item.fileCode.empty()) {
            items.push_back(item);
        }
    }
    return items;
}

std::string generateId(const std::string& prefix) {
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()).count();
    
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<> dis(0, 999999);
    
    std::stringstream ss;
    // Avoid locale-specific thousands separators in numeric IDs
    ss.imbue(std::locale::classic());
    if (!prefix.empty()) {
        ss << prefix;
    }
    ss << ms << "_" << std::setfill('0') << std::setw(6) << dis(gen);
    return ss.str();
}

} // namespace JsonHelper
