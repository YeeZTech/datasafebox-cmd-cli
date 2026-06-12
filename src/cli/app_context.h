#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_APP_CONTEXT_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_APP_CONTEXT_H_

#include "db/database.h"
#include "kernel/trammel_client.h"
#include "net/api_client.h"
#include "storage/disk_provisioner.h"

namespace cli_support {

// The dependencies a command needs to do its work. Composed at the dispatch boundary and passed
// down explicitly; Default() is the production composition root and the only place command code
// reads the process-wide instances (and their test overrides).
struct AppContext {
  Database& db;
  api_client::Client& api;
  kernel::TrammelClient& trammel;
  storage::DiskProvisioner& disk;

  static AppContext Default();
};

}  // namespace cli_support

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_APP_CONTEXT_H_
