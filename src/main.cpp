#include <iostream>
#include <locale>
#include <vector>

#include "cli/command_parser.h"
#include "db/database.h"
#include "net/sentry_client.h"

int main(int argc, char* argv[]) {
  sentry_client::InitIfConfigured();

  // Parse and execute command
  CommandParser parser(argc, argv);
  int result = parser.Execute();

  // Clean up
  Database::GetInstance().Close();
  sentry_client::Shutdown();

  return result;
}
