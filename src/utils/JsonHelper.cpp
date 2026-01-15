#include "JsonHelper.h"
#include "../db/Database.h"
#include <sstream>
#include <ctime>
#include <iomanip>
#include <random>
#include <algorithm>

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

std::string domainDetailToJson(const DomainDetail& detail) {
    std::stringstream ss;
    ss << "{";
    ss << "\"pubKey\":\"" << escapeJsonString(detail.pubKey) << "\",";
    ss << "\"privateKey\":\"" << escapeJsonString(detail.privateKey) << "\",";
    ss << "\"name\":\"" << escapeJsonString(detail.name) << "\",";
    ss << "\"creator\":\"" << escapeJsonString(detail.creator) << "\",";
    ss << "\"status\":\"" << escapeJsonString(detail.status) << "\",";
    ss << "\"payer\":\"" << escapeJsonString(detail.payer) << "\",";
    ss << "\"description\":\"" << escapeJsonString(detail.description) << "\",";
    ss << "\"createdAt\":\"" << escapeJsonString(detail.createdAt) << "\",";
    
    // visibleUsers array
    ss << "\"visibleUsers\":[";
    for (size_t i = 0; i < detail.visibleUsers.size(); ++i) {
        if (i > 0) ss << ",";
        ss << "{";
        const auto& user = detail.visibleUsers[i];
        bool first = true;
        for (const auto& kv : user) {
            if (!first) ss << ",";
            ss << "\"" << escapeJsonString(kv.first) << "\":\"" << escapeJsonString(kv.second) << "\"";
            first = false;
        }
        ss << "}";
    }
    ss << "],";
    
    // instances array
    ss << "\"instances\":[";
    for (size_t i = 0; i < detail.instances.size(); ++i) {
        if (i > 0) ss << ",";
        ss << "{";
        const auto& inst = detail.instances[i];
        bool first = true;
        for (const auto& kv : inst) {
            if (!first) ss << ",";
            ss << "\"" << escapeJsonString(kv.first) << "\":\"" << escapeJsonString(kv.second) << "\"";
            first = false;
        }
        ss << "}";
    }
    ss << "]";
    
    ss << "}";
    return ss.str();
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

// Parse array of objects
static std::vector<std::map<std::string, std::string>> parseJsonArrayOfObjects(const std::string& json) {
    std::vector<std::map<std::string, std::string>> result;
    if (json.empty() || json[0] != '[') return result;
    
    int depth = 0;
    size_t objStart = 0;
    for (size_t i = 0; i < json.length(); ++i) {
        if (json[i] == '{') {
            if (depth == 0) objStart = i;
            depth++;
        } else if (json[i] == '}') {
            depth--;
            if (depth == 0) {
                std::string objStr = json.substr(objStart, i - objStart + 1);
                result.push_back(parseJsonObject(objStr));
            }
        }
    }
    return result;
}

std::unique_ptr<DomainDetail> jsonToDomainDetail(const std::string& json) {
    if (json.empty()) return nullptr;
    
    auto detail = std::make_unique<DomainDetail>();
    detail->pubKey = extractJsonStringValue(json, "pubKey");
    detail->privateKey = extractJsonStringValue(json, "privateKey");
    detail->name = extractJsonStringValue(json, "name");
    detail->creator = extractJsonStringValue(json, "creator");
    detail->status = extractJsonStringValue(json, "status");
    detail->payer = extractJsonStringValue(json, "payer");
    detail->description = extractJsonStringValue(json, "description");
    detail->createdAt = extractJsonStringValue(json, "createdAt");
    
    std::string visibleUsersArr = extractJsonArray(json, "visibleUsers");
    detail->visibleUsers = parseJsonArrayOfObjects(visibleUsersArr);
    
    std::string instancesArr = extractJsonArray(json, "instances");
    detail->instances = parseJsonArrayOfObjects(instancesArr);
    
    return detail;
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

std::vector<std::string> parseWhitelistFromExtra(const std::string& extra) {
    std::vector<std::string> result;
    if (extra.empty()) return result;
    
    std::string whitelistArr = extractJsonArray(extra, "whitelist");
    return jsonArrayToVector(whitelistArr);
}

std::string generateTimestamp() {
    time_t now = time(nullptr);
    struct tm* tm_info = localtime(&now);
    
    std::stringstream ss;
    ss << std::setfill('0')
       << (tm_info->tm_year + 1900) << "-"
       << std::setw(2) << (tm_info->tm_mon + 1) << "-"
       << std::setw(2) << tm_info->tm_mday << " "
       << std::setw(2) << tm_info->tm_hour << ":"
       << std::setw(2) << tm_info->tm_min << ":"
       << std::setw(2) << tm_info->tm_sec;
    return ss.str();
}

std::string generateId(const std::string& prefix) {
    time_t now = time(nullptr);
    
    static std::random_device rd;
    static std::mt19937 gen(rd());
    static std::uniform_int_distribution<> dis(0, 999999);
    
    std::stringstream ss;
    if (!prefix.empty()) {
        ss << prefix;
    }
    ss << now << "_" << std::setfill('0') << std::setw(6) << dis(gen);
    return ss.str();
}

} // namespace JsonHelper
