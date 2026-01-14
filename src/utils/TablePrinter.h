#ifndef TABLE_PRINTER_H
#define TABLE_PRINTER_H

#include <string>
#include <vector>
#include <iostream>

class TablePrinter {
public:
    TablePrinter();
    
    // Add a header row
    void setHeaders(const std::vector<std::string>& headers);
    
    // Add a data row
    void addRow(const std::vector<std::string>& row);
    
    // Print the table to stdout
    void print() const;
    
    // Print as JSON format
    void printJson() const;
    
    // Clear all data
    void clear();
    
    // Set column widths (optional, auto-calculated if not set)
    void setColumnWidths(const std::vector<int>& widths);
    
    // Enable/disable color output
    void setColorEnabled(bool enabled);

private:
    std::vector<std::string> m_headers;
    std::vector<std::vector<std::string>> m_rows;
    std::vector<int> m_columnWidths;
    bool m_colorEnabled;
    
    std::vector<int> calculateColumnWidths() const;
    void printHorizontalLine(const std::vector<int>& widths, char left, char mid, char right, char line) const;
    std::string truncateString(const std::string& str, int maxWidth) const;
    int getDisplayWidth(const std::string& str) const;
};

// Utility functions for formatted output
namespace Output {
    void printSuccess(const std::string& message);
    void printError(const std::string& message);
    void printWarning(const std::string& message);
    void printInfo(const std::string& message);
    
    // Print key-value pair in a box
    void printKeyValue(const std::string& key, const std::string& value);
    
    // Print a section header
    void printSectionHeader(const std::string& title);
    
    // Print a detail box (for show commands)
    void printDetailBox(const std::string& title, const std::vector<std::pair<std::string, std::string>>& items);
    
    // Format file size
    std::string formatFileSize(long long bytes);
    
    // Confirm prompt
    bool confirm(const std::string& message, bool defaultYes = false);
}

#endif // TABLE_PRINTER_H
