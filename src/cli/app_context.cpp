#include "app_context.h"

#include "bridge/app_paths.h"
#include "config/cli_config.h"

namespace cli_support {
namespace {

bridge::DsccBridge* g_default_bridge = nullptr;

bridge::DsccBridge& DefaultBridge() {
  // Thin client: connects to the dvagentd daemon over its Unix domain socket
  // (DV_AGENT_SOCKET or the default /run/dvagent/dvagent.sock).
  static bridge::DsccBridge bridge;
  g_default_bridge = &bridge;
  return bridge;
}

bridge::BackendClient& DefaultBackend() {
  static bridge::BackendClient backend(QLatin1String(cli_config::CurrentProfile().api_base_url));
  return backend;
}

}  // namespace

AppContext AppContext::Default() { return AppContext{DefaultBridge(), DefaultBackend()}; }

void AppContext::ShutdownDefault() {
  if (g_default_bridge != nullptr) {
    g_default_bridge->Shutdown();
  }
}

}  // namespace cli_support
