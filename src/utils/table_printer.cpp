#include "table_printer.h"

#include <QString>
#include <algorithm>
#include <iomanip>
#include <sstream>

#include "telemetry/sentry_client.h"
#include "utils.h"

TablePrinter::TablePrinter() : color_enabled_(true) {}

void TablePrinter::SetHeaders(const std::vector<std::string>& headers) { headers_ = headers; }

void TablePrinter::AddRow(const std::vector<std::string>& row) { rows_.push_back(row); }

void TablePrinter::Clear() {
  headers_.clear();
  rows_.clear();
  column_widths_.clear();
}

void TablePrinter::SetColumnWidths(const std::vector<int>& widths) { column_widths_ = widths; }

void TablePrinter::SetColorEnabled(bool enabled) { color_enabled_ = enabled; }

int TablePrinter::GetDisplayWidth(const std::string& str) const {
  int width = 0;
  for (size_t i = 0; i < str.length();) {
    unsigned char c = str[i];
    if (c < 0x80) {
      width += 1;
      i += 1;
    } else if ((c & 0xE0) == 0xC0) {
      width += 1;
      i += 2;
    } else if ((c & 0xF0) == 0xE0) {
      // CJK characters are typically 2 columns wide
      width += 2;
      i += 3;
    } else if ((c & 0xF8) == 0xF0) {
      width += 2;
      i += 4;
    } else {
      width += 1;
      i += 1;
    }
  }
  return width;
}

std::vector<int> TablePrinter::CalculateColumnWidths() const {
  if (!column_widths_.empty()) {
    return column_widths_;
  }

  std::vector<int> widths(headers_.size(), 0);

  // Consider header widths
  for (size_t i = 0; i < headers_.size(); ++i) {
    widths[i] = std::max(widths[i], GetDisplayWidth(headers_[i]));
  }

  // Consider row widths
  for (const auto& row : rows_) {
    for (size_t i = 0; i < row.size() && i < widths.size(); ++i) {
      widths[i] = std::max(widths[i], GetDisplayWidth(row[i]));
    }
  }

  // Add padding
  for (auto& w : widths) {
    w += 2;
  }

  return widths;
}

std::string TablePrinter::TruncateString(const std::string& str, int max_width) const {
  int display_width = GetDisplayWidth(str);
  if (display_width <= max_width) {
    return str;
  }

  std::string result;
  int width = 0;
  for (size_t i = 0; i < str.length();) {
    unsigned char c = str[i];
    int char_width = 1;
    int char_bytes = 1;

    if (c < 0x80) {
      char_width = 1;
      char_bytes = 1;
    } else if ((c & 0xE0) == 0xC0) {
      char_width = 1;
      char_bytes = 2;
    } else if ((c & 0xF0) == 0xE0) {
      char_width = 2;
      char_bytes = 3;
    } else if ((c & 0xF8) == 0xF0) {
      char_width = 2;
      char_bytes = 4;
    }

    if (width + char_width + 3 > max_width) {
      result += "...";
      break;
    }

    for (int j = 0; j < char_bytes && i + j < str.length(); ++j) {
      result += str[i + j];
    }
    width += char_width;
    i += char_bytes;
  }

  return result;
}

void TablePrinter::PrintHorizontalLine(const std::vector<int>& widths, char left, char mid,
                                       char right, char line) const {
  std::cout << left;
  for (size_t i = 0; i < widths.size(); ++i) {
    for (int j = 0; j < widths[i]; ++j) {
      std::cout << line;
    }
    if (i < widths.size() - 1) {
      std::cout << mid;
    }
  }
  std::cout << right << std::endl;
}

void TablePrinter::Print() const {
  if (headers_.empty()) {
    return;
  }

  std::vector<int> widths = CalculateColumnWidths();

  // Top border
  PrintHorizontalLine(widths, '+', '+', '+', '-');

  // Header row
  std::cout << "|";
  for (size_t i = 0; i < headers_.size(); ++i) {
    std::string header = TruncateString(headers_[i], widths[i] - 2);
    int display_width = GetDisplayWidth(header);
    int padding = widths[i] - display_width;
    int left_pad = padding / 2;
    int right_pad = padding - left_pad;

    for (int j = 0; j < left_pad; ++j) {
      std::cout << " ";
    }
    std::cout << header;
    for (int j = 0; j < right_pad; ++j) {
      std::cout << " ";
    }
    std::cout << "|";
  }
  std::cout << std::endl;

  // Header separator
  PrintHorizontalLine(widths, '+', '+', '+', '-');

  // Data rows
  for (const auto& row : rows_) {
    std::cout << "|";
    for (size_t i = 0; i < widths.size(); ++i) {
      std::string cell = (i < row.size()) ? TruncateString(row[i], widths[i] - 2) : "";
      int display_width = GetDisplayWidth(cell);
      int padding = widths[i] - display_width;

      std::cout << " " << cell;
      for (int j = 0; j < padding - 1; ++j) {
        std::cout << " ";
      }
      std::cout << "|";
    }
    std::cout << std::endl;
  }

  // Bottom border
  PrintHorizontalLine(widths, '+', '+', '+', '-');
}

void TablePrinter::PrintJson() const {
  std::cout << "[" << std::endl;
  for (size_t i = 0; i < rows_.size(); ++i) {
    std::cout << "  {" << std::endl;
    for (size_t j = 0; j < headers_.size() && j < rows_[i].size(); ++j) {
      std::cout << "    \"" << headers_[j] << "\": \"" << rows_[i][j] << "\"";
      if (j < headers_.size() - 1 && j < rows_[i].size() - 1) {
        std::cout << ",";
      }
      std::cout << std::endl;
    }
    std::cout << "  }";
    if (i < rows_.size() - 1) {
      std::cout << ",";
    }
    std::cout << std::endl;
  }
  std::cout << "]" << std::endl;
}

namespace output {
namespace {

// 这一层是整个 CLI 唯一的用户可见输出出口，所以在这里插一次桩就等于覆盖了全部
// 调用点。刻意只发 breadcrumb 而不发事件：被删掉的旧实现把每次 PrintError 都
// 变成 Issue，结果用户敲错命令也占一条。真正的 Issue 由 main() 按退出码决定。
void Breadcrumb(const char* level, const std::string& message) {
  telemetry::AddBreadcrumb(QStringLiteral("cli"), QLatin1String(level),
                           QString::fromStdString(message));
}

}  // namespace

void PrintSuccess(const std::string& message) {
  std::cout << message << std::endl;
  Breadcrumb("info", message);
}

void PrintError(const std::string& message) {
  std::cerr << "错误: " << message << std::endl;
  Breadcrumb("error", message);
}

void PrintWarning(const std::string& message) {
  std::cout << "警告: " << message << std::endl;
  Breadcrumb("warning", message);
}

void PrintInfo(const std::string& message) {
  std::cout << message << std::endl;
  Breadcrumb("info", message);
}

void PrintKeyValue(const std::string& key, const std::string& value) {
  std::cout << key << ": " << value << std::endl;
}

void PrintSectionHeader(const std::string& title) {
  std::cout << std::endl;
  std::cout << "【" << title << "】" << std::endl;
}

void PrintDetailBox(const std::string& title,
                    const std::vector<std::pair<std::string, std::string>>& items) {
  // Calculate max key width
  int max_key_width = 0;
  for (const auto& item : items) {
    int width = 0;
    for (size_t i = 0; i < item.first.length();) {
      unsigned char c = item.first[i];
      if (c < 0x80) {
        width += 1;
        i += 1;
      } else if ((c & 0xE0) == 0xC0) {
        width += 1;
        i += 2;
      } else if ((c & 0xF0) == 0xE0) {
        width += 2;
        i += 3;
      } else {
        width += 1;
        i += 1;
      }
    }
    max_key_width = std::max(max_key_width, width);
  }
  max_key_width += 2;

  // Calculate total width
  int total_width = 60;

  // Print title
  std::cout << std::endl;
  std::cout << "+" << std::string(total_width - 2, '-') << "+" << std::endl;
  std::cout << "| " << title;
  int title_pad = total_width - 4 - title.length();
  // Adjust for CJK characters in title
  for (size_t i = 0; i < title.length();) {
    unsigned char c = title[i];
    if ((c & 0xF0) == 0xE0) {
      title_pad -= 1;
      i += 3;
    } else if ((c & 0xE0) == 0xC0) {
      i += 2;
    } else {
      i += 1;
    }
  }
  if (title_pad > 0) {
    std::cout << std::string(title_pad, ' ');
  }
  std::cout << " |" << std::endl;
  std::cout << "+" << std::string(max_key_width, '-') << "+"
            << std::string(total_width - max_key_width - 3, '-') << "+" << std::endl;

  // Print items
  for (const auto& item : items) {
    std::cout << "| " << item.first;
    int key_width = 0;
    for (size_t i = 0; i < item.first.length();) {
      unsigned char c = item.first[i];
      if (c < 0x80) {
        key_width += 1;
        i += 1;
      } else if ((c & 0xE0) == 0xC0) {
        key_width += 1;
        i += 2;
      } else if ((c & 0xF0) == 0xE0) {
        key_width += 2;
        i += 3;
      } else {
        key_width += 1;
        i += 1;
      }
    }
    int key_pad = max_key_width - key_width - 1;
    if (key_pad > 0) {
      std::cout << std::string(key_pad, ' ');
    }
    std::cout << "| " << item.second;

    int val_width = 0;
    for (size_t i = 0; i < item.second.length();) {
      unsigned char c = item.second[i];
      if (c < 0x80) {
        val_width += 1;
        i += 1;
      } else if ((c & 0xE0) == 0xC0) {
        val_width += 1;
        i += 2;
      } else if ((c & 0xF0) == 0xE0) {
        val_width += 2;
        i += 3;
      } else {
        val_width += 1;
        i += 1;
      }
    }
    int val_pad = total_width - max_key_width - val_width - 4;
    if (val_pad > 0) {
      std::cout << std::string(val_pad, ' ');
    }
    std::cout << " |" << std::endl;
  }

  std::cout << "+" << std::string(max_key_width, '-') << "+"
            << std::string(total_width - max_key_width - 3, '-') << "+" << std::endl;
}

std::string FormatFileSize(long long bytes) {
  // 只此一份实现（utils::FormatBytes），与网关的 sizeText 同源。
  return ::utils::FormatBytes(bytes < 0 ? 0ULL : static_cast<unsigned long long>(bytes));
}

bool Confirm(const std::string& message, bool default_yes) {
  std::string prompt = default_yes ? "[Y/n]" : "[y/N]";
  std::cout << message << " " << prompt << ": ";

  std::string input;
  std::getline(std::cin, input);

  if (input.empty()) {
    return default_yes;
  }

  char c = std::tolower(input[0]);
  return (c == 'y');
}

}  // namespace output
