#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_SENTRY_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_SENTRY_CLIENT_H_

#include <string>

namespace sentry_client {

enum class Severity {
  kWarning,
  kError,
};

bool IsConfigured();
bool InitIfConfigured(std::string* error = nullptr);
bool CaptureMessage(Severity severity, const std::string& message);
bool CaptureWarning(const std::string& message);
bool CaptureError(const std::string& message);
void Shutdown();

}  // namespace sentry_client

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_SENTRY_CLIENT_H_
