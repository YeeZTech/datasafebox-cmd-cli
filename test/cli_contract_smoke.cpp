#include <iostream>
#include <string>
#include <vector>

#include "cli/command_parser.h"
#include "cli/message_commands.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

CommandParser MakeParser(const std::vector<std::string>& args) {
  std::vector<std::string> storage = args;
  std::vector<char*> argv;
  argv.reserve(storage.size());
  for (auto& arg : storage) {
    argv.push_back(arg.empty() ? const_cast<char*>("") : &arg[0]);
  }
  return CommandParser(static_cast<int>(argv.size()), argv.data());
}

}  // namespace

int main() {
  {
    CommandParser parser =
        MakeParser({"dv", "message", "list", "--no-color", "--debug", "-q", "--force",
                    "--format=json", "--page", "2", "--filter", "unread"});
    const CommandOptions& options = parser.GetOptions();
    CHECK_OR_FAIL(parser.GetCommandGroup() == "message", "command group parse failed");
    CHECK_OR_FAIL(parser.GetAction() == "list", "action parse failed");
    CHECK_OR_FAIL(options.no_color, "postfix --no-color should set the flag");
    CHECK_OR_FAIL(options.debug, "postfix --debug should set the flag");
    CHECK_OR_FAIL(options.quiet, "postfix --quiet should set the flag");
    CHECK_OR_FAIL(options.force, "postfix --force should set the flag");
    CHECK_OR_FAIL(options.format == "json", "postfix --format should update format");
    CHECK_OR_FAIL(options.GetOption("page") == "2", "page option missing");
    CHECK_OR_FAIL(options.GetOption("filter") == "unread", "filter option missing");
  }

  {
    CommandParser parser = MakeParser(
        {"dv", "--format=table", "--debug", "message", "list", "--unknown", "value"});
    const CommandOptions& options = parser.GetOptions();
    CHECK_OR_FAIL(parser.GetCommandGroup() == "message", "prefix command group parse failed");
    CHECK_OR_FAIL(parser.GetAction() == "list", "prefix action parse failed");
    CHECK_OR_FAIL(options.debug, "prefix --debug should set the flag");
    CHECK_OR_FAIL(options.format == "table", "prefix --format=value should set format");
    CHECK_OR_FAIL(options.GetOption("unknown") == "value", "unknown option should be preserved");
  }

  {
    CommandOptions options;
    options.options["page"] = "abc";
    const int rc = message_commands::List(options);
    CHECK_OR_FAIL(rc == 2, "invalid page should return argument error");
  }

  {
    CommandOptions options;
    options.options["size"] = "0";
    const int rc = message_commands::List(options);
    CHECK_OR_FAIL(rc == 2, "non-positive size should return argument error");
  }

  return 0;
}
