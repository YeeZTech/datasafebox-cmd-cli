#ifndef DATASAFEBOX_CMD_CLI_SRC_UTILS_TABLE_PRINTER_H_
#define DATASAFEBOX_CMD_CLI_SRC_UTILS_TABLE_PRINTER_H_

#include <iostream>
#include <string>
#include <vector>

class TablePrinter {
 public:
  TablePrinter();

  // Add a header row
  void SetHeaders(const std::vector<std::string>& headers);

  // Add a data row
  void AddRow(const std::vector<std::string>& row);

  // Print the table to stdout
  void Print() const;

  // Print as JSON format
  void PrintJson() const;

  // Clear all data
  void Clear();

  // Set column widths (optional, auto-calculated if not set)
  void SetColumnWidths(const std::vector<int>& widths);

  // Enable/disable color output
  void SetColorEnabled(bool enabled);

 private:
  std::vector<std::string> headers_;
  std::vector<std::vector<std::string>> rows_;
  std::vector<int> column_widths_;
  bool color_enabled_;

  std::vector<int> CalculateColumnWidths() const;
  void PrintHorizontalLine(const std::vector<int>& widths, char left, char mid, char right,
                           char line) const;
  std::string TruncateString(const std::string& str, int max_width) const;
  int GetDisplayWidth(const std::string& str) const;
};

// Utility functions for formatted output
namespace output {
void PrintSuccess(const std::string& message);
void PrintError(const std::string& message);
void PrintWarning(const std::string& message);
void PrintInfo(const std::string& message);

// Print key-value pair in a box
void PrintKeyValue(const std::string& key, const std::string& value);

// Print a section header
void PrintSectionHeader(const std::string& title);

// Print a detail box (for show commands)
void PrintDetailBox(const std::string& title,
                    const std::vector<std::pair<std::string, std::string>>& items);

// Format file size
std::string FormatFileSize(long long bytes);

// Confirm prompt
bool Confirm(const std::string& message, bool default_yes = false);
}  // namespace output

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_TABLE_PRINTER_H_
