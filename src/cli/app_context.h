#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_APP_CONTEXT_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_APP_CONTEXT_H_

#include "bridge/backend_client.h"
#include "bridge/casdoor_client.h"
#include "cli/sdk_facade.h"

namespace cli_support {

// The dependencies a command needs to do its work. Composed at the dispatch boundary and passed
// down explicitly; Default() is the production composition root. 业务数据统一走 DSCC-SDK
// (bridge)；登录回调/欠费检查走 backend；用户信息/用户检索走 casdoor（与桌面端一致）。
struct AppContext {
  bridge::DsccBridge& bridge;
  bridge::BackendClient& backend;
  bridge::CasdoorClient& casdoor;

  static AppContext Default();
  // 进程退出前调用，确保 UserAssets 在 QCoreApplication 析构前关停。
  static void ShutdownDefault();
};

}  // namespace cli_support

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_APP_CONTEXT_H_
