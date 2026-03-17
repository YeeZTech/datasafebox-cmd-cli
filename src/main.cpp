#include <iostream>
#include <locale>
#include <vector>

#include "cli/command_parser.h"
#include "db/database.h"

int main(int argc, char* argv[]) {
  // Initialize database connection
  Database& db = Database::GetInstance();
  if (!db.Open()) {
    std::cerr << u8"警告: 无法打开数据库，部分功能可能无法使用" << std::endl;
  }

  // Parse and execute command
  CommandParser parser(argc, argv);
  int result = parser.Execute();

  // Clean up
  db.Close();

  return result;
}
