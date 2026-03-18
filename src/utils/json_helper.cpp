#include "json_helper.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>

#include "db/database.h"

namespace json_helper {

std::string EscapeJsonString(const std::string& str) {
  std::string result;
  for (char c : str) {
    switch (c) {
      case '"':
        result += "\\\"";
        break;
      case '\\':
        result += "\\\\";
        break;
      case '\b':
        result += "\\b";
        break;
      case '\f':
        result += "\\f";
        break;
      case '\n':
        result += "\\n";
        break;
      case '\r':
        result += "\\r";
        break;
      case '\t':
        result += "\\t";
        break;
      default:
        result += c;
    }
  }
  return result;
}

std::string UnescapeJsonString(const std::string& str) {
  std::string result;
  bool escape = false;
  for (size_t i = 0; i < str.length(); ++i) {
    if (escape) {
      switch (str[i]) {
        case '"':
          result += '"';
          break;
        case '\\':
          result += '\\';
          break;
        case 'b':
          result += '\b';
          break;
        case 'f':
          result += '\f';
          break;
        case 'n':
          result += '\n';
          break;
        case 'r':
          result += '\r';
          break;
        case 't':
          result += '\t';
          break;
        default:
          result += str[i];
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

std::string VectorToJsonArray(const std::vector<std::string>& vec) {
  std::stringstream ss;
  ss << "[";
  for (size_t i = 0; i < vec.size(); ++i) {
    if (i > 0) ss << ",";
    ss << "\"" << EscapeJsonString(vec[i]) << "\"";
  }
  ss << "]";
  return ss.str();
}

std::vector<std::string> JsonArrayToVector(const std::string& json) {
  std::vector<std::string> result;
  if (json.empty() || json[0] != '[') return result;

  bool in_string = false;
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
      if (in_string) {
        result.push_back(UnescapeJsonString(current));
        current.clear();
      }
      in_string = !in_string;
      continue;
    }

    if (in_string) {
      current += c;
    }
  }

  return result;
}

// Simple JSON string value extractor
static std::string ExtractJsonStringValue(const std::string& json, const std::string& key) {
  std::string search_key = "\"" + key + "\":";
  size_t pos = json.find(search_key);
  if (pos == std::string::npos) return "";

  pos += search_key.length();
  while (pos < json.length() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;

  if (pos >= json.length() || json[pos] != '"') return "";
  ++pos;

  std::string result;
  bool escape = false;
  while (pos < json.length()) {
    char c = json[pos++];
    if (escape) {
      switch (c) {
        case '"':
          result += '"';
          break;
        case '\\':
          result += '\\';
          break;
        case 'n':
          result += '\n';
          break;
        case 'r':
          result += '\r';
          break;
        case 't':
          result += '\t';
          break;
        default:
          result += c;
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
static std::string ExtractJsonArray(const std::string& json, const std::string& key) {
  std::string search_key = "\"" + key + "\":";
  size_t pos = json.find(search_key);
  if (pos == std::string::npos) return "[]";

  pos += search_key.length();
  while (pos < json.length() && (json[pos] == ' ' || json[pos] == '\t')) ++pos;

  if (pos >= json.length() || json[pos] != '[') return "[]";

  int depth = 0;
  size_t start = pos;
  while (pos < json.length()) {
    if (json[pos] == '[')
      depth++;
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
static std::string ExtractNestedObject(const std::string& json, size_t start) {
  if (start >= json.length() || json[start] != '{') return "{}";
  int depth = 0;
  size_t end = start;
  bool in_string = false;
  bool escape = false;
  while (end < json.length()) {
    char c = json[end];
    if (escape) {
      escape = false;
    } else if (c == '\\') {
      escape = true;
    } else if (c == '"') {
      in_string = !in_string;
    } else if (!in_string) {
      if (c == '{')
        depth++;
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
static std::string ExtractNestedArray(const std::string& json, size_t start) {
  if (start >= json.length() || json[start] != '[') return "[]";
  int depth = 0;
  size_t end = start;
  bool in_string = false;
  bool escape = false;
  while (end < json.length()) {
    char c = json[end];
    if (escape) {
      escape = false;
    } else if (c == '\\') {
      escape = true;
    } else if (c == '"') {
      in_string = !in_string;
    } else if (!in_string) {
      if (c == '[')
        depth++;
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

std::map<std::string, std::string> ParseJsonObject(const std::string& json) {
  std::map<std::string, std::string> result;
  if (json.empty() || json[0] != '{') return result;

  size_t i = 1;
  while (i < json.length()) {
    // Skip whitespace
    while (i < json.length() &&
           (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == ','))
      ++i;
    if (i >= json.length() || json[i] == '}') break;

    // Parse key
    if (json[i] != '"') {
      ++i;
      continue;
    }
    ++i;
    std::string key;
    while (i < json.length() && json[i] != '"') {
      key += json[i++];
    }
    ++i;  // skip closing quote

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
            case '"':
              value += '"';
              break;
            case '\\':
              value += '\\';
              break;
            case 'n':
              value += '\n';
              break;
            default:
              value += json[i];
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
      ++i;  // skip closing quote
      result[key] = value;
    } else if (i < json.length() && json[i] == '{') {
      std::string obj_str = ExtractNestedObject(json, i);
      result[key] = obj_str;
      i += obj_str.length();
    } else if (i < json.length() && json[i] == '[') {
      std::string arr_str = ExtractNestedArray(json, i);
      result[key] = arr_str;
      i += arr_str.length();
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

std::vector<std::map<std::string, std::string>> ParseJsonArray(const std::string& json) {
  std::vector<std::map<std::string, std::string>> result;
  if (json.empty() || json[0] != '[') return result;

  size_t i = 1;
  while (i < json.length()) {
    // Skip whitespace and commas
    while (i < json.length() &&
           (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == ','))
      ++i;
    if (i >= json.length() || json[i] == ']') break;

    // Look for object start
    if (json[i] == '{') {
      std::string obj_str = ExtractNestedObject(json, i);
      result.push_back(ParseJsonObject(obj_str));
      i += obj_str.length();
    } else {
      ++i;
    }
  }
  return result;
}

std::vector<std::string> ParseWhitelistFromExtra(const std::string& extra) {
  std::vector<std::string> result;
  if (extra.empty()) return result;

  std::string whitelist_arr = ExtractJsonArray(extra, "whitelist");
  return JsonArrayToVector(whitelist_arr);
}

std::string GenerateTimestamp() {
  auto now = std::chrono::system_clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
  time_t sec = std::chrono::system_clock::to_time_t(now);
  struct tm* tm_info = localtime(&sec);

  std::stringstream ss;
  ss << std::setfill('0') << (tm_info->tm_year + 1900) << "-" << std::setw(2)
     << (tm_info->tm_mon + 1) << "-" << std::setw(2) << tm_info->tm_mday << " " << std::setw(2)
     << tm_info->tm_hour << ":" << std::setw(2) << tm_info->tm_min << ":" << std::setw(2)
     << tm_info->tm_sec << "." << std::setw(3) << ms.count();
  return ss.str();
}

std::string FileItemsToJsonArray(const std::vector<FileItem>& items) {
  std::stringstream ss;
  ss.imbue(std::locale::classic());
  ss << "[";
  for (size_t i = 0; i < items.size(); ++i) {
    if (i > 0) ss << ",";
    const auto& f = items[i];
    ss << "{"
       << "\"file_code\":\"" << EscapeJsonString(f.file_code) << "\","
       << "\"file_name\":\"" << EscapeJsonString(f.file_name) << "\","
       << "\"file_path\":\"" << EscapeJsonString(f.file_path) << "\","
       << "\"file_hash\":\"" << EscapeJsonString(f.file_hash) << "\","
       << "\"approve_sig\":\"" << EscapeJsonString(f.approve_sig) << "\",";
    if (!f.status.empty()) {
      ss << "\"status\":\"" << EscapeJsonString(f.status) << "\",";
    }
    ss << "\"file_size\":" << f.file_size << "}";
  }
  ss << "]";
  return ss.str();
}

std::vector<FileItem> JsonArrayToFileItems(const std::string& json) {
  std::vector<FileItem> items;
  auto objs = ParseJsonArray(json);
  for (const auto& obj : objs) {
    FileItem item;
    auto pick = [&obj](const std::string& key, const std::string& alt) -> std::string {
      auto it = obj.find(key);
      if (it != obj.end()) return it->second;
      if (!alt.empty()) {
        it = obj.find(alt);
        if (it != obj.end()) return it->second;
      }
      return "";
    };
    item.file_name = pick("file_name", "fileName");
    item.file_path = pick("file_path", "filePath");
    item.file_hash = pick("file_hash", "fileHash");
    item.approve_sig = pick("approve_sig", "approveSig");
    item.file_code = pick("file_code", "fileCode");
    item.status = pick("status", "");
    std::string size_str = pick("file_size", "fileSize");
    if (!size_str.empty()) {
      try {
        item.file_size = std::stoll(size_str);
      } catch (...) {
      }
    }
    if (!item.file_path.empty() || !item.file_name.empty() || !item.file_code.empty()) {
      items.push_back(item);
    }
  }
  return items;
}

std::string GenerateId(const std::string& prefix) {
  auto now = std::chrono::system_clock::now();
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();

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

}  // namespace json_helper
