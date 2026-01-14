#include "TablePrinter.h"
#include <algorithm>
#include <iomanip>
#include <sstream>

TablePrinter::TablePrinter() : m_colorEnabled(true) {}

void TablePrinter::setHeaders(const std::vector<std::string>& headers) {
    m_headers = headers;
}

void TablePrinter::addRow(const std::vector<std::string>& row) {
    m_rows.push_back(row);
}

void TablePrinter::clear() {
    m_headers.clear();
    m_rows.clear();
    m_columnWidths.clear();
}

void TablePrinter::setColumnWidths(const std::vector<int>& widths) {
    m_columnWidths = widths;
}

void TablePrinter::setColorEnabled(bool enabled) {
    m_colorEnabled = enabled;
}

int TablePrinter::getDisplayWidth(const std::string& str) const {
    int width = 0;
    for (size_t i = 0; i < str.length(); ) {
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

std::vector<int> TablePrinter::calculateColumnWidths() const {
    if (!m_columnWidths.empty()) {
        return m_columnWidths;
    }
    
    std::vector<int> widths(m_headers.size(), 0);
    
    // Consider header widths
    for (size_t i = 0; i < m_headers.size(); ++i) {
        widths[i] = std::max(widths[i], getDisplayWidth(m_headers[i]));
    }
    
    // Consider row widths
    for (const auto& row : m_rows) {
        for (size_t i = 0; i < row.size() && i < widths.size(); ++i) {
            widths[i] = std::max(widths[i], getDisplayWidth(row[i]));
        }
    }
    
    // Add padding
    for (auto& w : widths) {
        w += 2;
    }
    
    return widths;
}

std::string TablePrinter::truncateString(const std::string& str, int maxWidth) const {
    int displayWidth = getDisplayWidth(str);
    if (displayWidth <= maxWidth) {
        return str;
    }
    
    std::string result;
    int width = 0;
    for (size_t i = 0; i < str.length(); ) {
        unsigned char c = str[i];
        int charWidth = 1;
        int charBytes = 1;
        
        if (c < 0x80) {
            charWidth = 1;
            charBytes = 1;
        } else if ((c & 0xE0) == 0xC0) {
            charWidth = 1;
            charBytes = 2;
        } else if ((c & 0xF0) == 0xE0) {
            charWidth = 2;
            charBytes = 3;
        } else if ((c & 0xF8) == 0xF0) {
            charWidth = 2;
            charBytes = 4;
        }
        
        if (width + charWidth + 3 > maxWidth) {
            result += "...";
            break;
        }
        
        for (int j = 0; j < charBytes && i + j < str.length(); ++j) {
            result += str[i + j];
        }
        width += charWidth;
        i += charBytes;
    }
    
    return result;
}

void TablePrinter::printHorizontalLine(const std::vector<int>& widths, char left, char mid, char right, char line) const {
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

void TablePrinter::print() const {
    if (m_headers.empty()) return;
    
    std::vector<int> widths = calculateColumnWidths();
    
    // Top border
    printHorizontalLine(widths, '+', '+', '+', '-');
    
    // Header row
    std::cout << "|";
    for (size_t i = 0; i < m_headers.size(); ++i) {
        std::string header = truncateString(m_headers[i], widths[i] - 2);
        int displayWidth = getDisplayWidth(header);
        int padding = widths[i] - displayWidth;
        int leftPad = padding / 2;
        int rightPad = padding - leftPad;
        
        for (int j = 0; j < leftPad; ++j) std::cout << " ";
        std::cout << header;
        for (int j = 0; j < rightPad; ++j) std::cout << " ";
        std::cout << "|";
    }
    std::cout << std::endl;
    
    // Header separator
    printHorizontalLine(widths, '+', '+', '+', '-');
    
    // Data rows
    for (const auto& row : m_rows) {
        std::cout << "|";
        for (size_t i = 0; i < widths.size(); ++i) {
            std::string cell = (i < row.size()) ? truncateString(row[i], widths[i] - 2) : "";
            int displayWidth = getDisplayWidth(cell);
            int padding = widths[i] - displayWidth;
            
            std::cout << " " << cell;
            for (int j = 0; j < padding - 1; ++j) std::cout << " ";
            std::cout << "|";
        }
        std::cout << std::endl;
    }
    
    // Bottom border
    printHorizontalLine(widths, '+', '+', '+', '-');
}

void TablePrinter::printJson() const {
    std::cout << "[" << std::endl;
    for (size_t i = 0; i < m_rows.size(); ++i) {
        std::cout << "  {" << std::endl;
        for (size_t j = 0; j < m_headers.size() && j < m_rows[i].size(); ++j) {
            std::cout << "    \"" << m_headers[j] << "\": \"" << m_rows[i][j] << "\"";
            if (j < m_headers.size() - 1 && j < m_rows[i].size() - 1) {
                std::cout << ",";
            }
            std::cout << std::endl;
        }
        std::cout << "  }";
        if (i < m_rows.size() - 1) {
            std::cout << ",";
        }
        std::cout << std::endl;
    }
    std::cout << "]" << std::endl;
}

namespace Output {

void printSuccess(const std::string& message) {
    std::cout << message << std::endl;
}

void printError(const std::string& message) {
    std::cerr << "错误: " << message << std::endl;
}

void printWarning(const std::string& message) {
    std::cout << "警告: " << message << std::endl;
}

void printInfo(const std::string& message) {
    std::cout << message << std::endl;
}

void printKeyValue(const std::string& key, const std::string& value) {
    std::cout << key << ": " << value << std::endl;
}

void printSectionHeader(const std::string& title) {
    std::cout << std::endl;
    std::cout << "【" << title << "】" << std::endl;
}

void printDetailBox(const std::string& title, const std::vector<std::pair<std::string, std::string>>& items) {
    // Calculate max key width
    int maxKeyWidth = 0;
    for (const auto& item : items) {
        int width = 0;
        for (size_t i = 0; i < item.first.length(); ) {
            unsigned char c = item.first[i];
            if (c < 0x80) { width += 1; i += 1; }
            else if ((c & 0xE0) == 0xC0) { width += 1; i += 2; }
            else if ((c & 0xF0) == 0xE0) { width += 2; i += 3; }
            else { width += 1; i += 1; }
        }
        maxKeyWidth = std::max(maxKeyWidth, width);
    }
    maxKeyWidth += 2;
    
    // Calculate total width
    int totalWidth = 60;
    
    // Print title
    std::cout << std::endl;
    std::cout << "+" << std::string(totalWidth - 2, '-') << "+" << std::endl;
    std::cout << "| " << title;
    int titlePad = totalWidth - 4 - title.length();
    // Adjust for CJK characters in title
    for (size_t i = 0; i < title.length(); ) {
        unsigned char c = title[i];
        if ((c & 0xF0) == 0xE0) { titlePad -= 1; i += 3; }
        else if ((c & 0xE0) == 0xC0) { i += 2; }
        else { i += 1; }
    }
    if (titlePad > 0) std::cout << std::string(titlePad, ' ');
    std::cout << " |" << std::endl;
    std::cout << "+" << std::string(maxKeyWidth, '-') << "+" << std::string(totalWidth - maxKeyWidth - 3, '-') << "+" << std::endl;
    
    // Print items
    for (const auto& item : items) {
        std::cout << "| " << item.first;
        int keyWidth = 0;
        for (size_t i = 0; i < item.first.length(); ) {
            unsigned char c = item.first[i];
            if (c < 0x80) { keyWidth += 1; i += 1; }
            else if ((c & 0xE0) == 0xC0) { keyWidth += 1; i += 2; }
            else if ((c & 0xF0) == 0xE0) { keyWidth += 2; i += 3; }
            else { keyWidth += 1; i += 1; }
        }
        int keyPad = maxKeyWidth - keyWidth - 1;
        if (keyPad > 0) std::cout << std::string(keyPad, ' ');
        std::cout << "| " << item.second;
        
        int valWidth = 0;
        for (size_t i = 0; i < item.second.length(); ) {
            unsigned char c = item.second[i];
            if (c < 0x80) { valWidth += 1; i += 1; }
            else if ((c & 0xE0) == 0xC0) { valWidth += 1; i += 2; }
            else if ((c & 0xF0) == 0xE0) { valWidth += 2; i += 3; }
            else { valWidth += 1; i += 1; }
        }
        int valPad = totalWidth - maxKeyWidth - valWidth - 4;
        if (valPad > 0) std::cout << std::string(valPad, ' ');
        std::cout << " |" << std::endl;
    }
    
    std::cout << "+" << std::string(maxKeyWidth, '-') << "+" << std::string(totalWidth - maxKeyWidth - 3, '-') << "+" << std::endl;
}

std::string formatFileSize(long long bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    int unitIndex = 0;
    double size = static_cast<double>(bytes);
    
    while (size >= 1024 && unitIndex < 4) {
        size /= 1024;
        unitIndex++;
    }
    
    std::stringstream ss;
    if (unitIndex == 0) {
        ss << bytes << " " << units[unitIndex];
    } else {
        ss << std::fixed << std::setprecision(1) << size << " " << units[unitIndex];
    }
    return ss.str();
}

bool confirm(const std::string& message, bool defaultYes) {
    std::string prompt = defaultYes ? "[Y/n]" : "[y/N]";
    std::cout << message << " " << prompt << ": ";
    
    std::string input;
    std::getline(std::cin, input);
    
    if (input.empty()) {
        return defaultYes;
    }
    
    char c = std::tolower(input[0]);
    return (c == 'y');
}

} // namespace Output
