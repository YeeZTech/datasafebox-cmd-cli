#include "app_context.h"

#include "bridge/app_paths.h"
#include "config/cli_config.h"

namespace cli_support {
namespace {

bridge::DsccBridge* g_default_bridge = nullptr;

bridge::DsccBridge& DefaultBridge() {
  static bridge::DsccBridge bridge(app_paths::MetaDbPath(), app_paths::DataRoot(),
                                   QLatin1String(cli_config::CurrentProfile().api_base_url));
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
