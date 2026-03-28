#include <iostream>
#include <locale>
#include <vector>

#include "cli/command_parser.h"
#include "db/database.h"

int main(int argc, char* argv[]) {
  // Parse and execute command
  CommandParser parser(argc, argv);
  int result = parser.Execute();

  // Clean up
  Database::GetInstance().Close();

  return result;
}
