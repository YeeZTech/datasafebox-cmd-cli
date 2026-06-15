#include "cli/commands/auth/common.h"

#include <cctype>
#include <iomanip>
#include <locale>
#include <sstream>

namespace auth_commands {

std::string TrimTrailingSlashes(std::string value) {
  while (!value.empty() && value.back() == '/') {
    value.pop_back();
  }
  return value;
}

std::string UrlEncode(const std::string& value) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::uppercase << std::hex;

  for (unsigned char ch : value) {
    if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
      out << static_cast<char>(ch);
      continue;
    }
    out << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(ch);
  }

  return out.str();
}

}  // namespace auth_commands
