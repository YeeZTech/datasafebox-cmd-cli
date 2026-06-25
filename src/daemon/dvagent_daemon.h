#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_DVAGENT_DAEMON_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_DVAGENT_DAEMON_H_

#include <memory>
#include <string>

#include <grpcpp/grpcpp.h>

#include "bridge/backend_client.h"
#include "bridge/dscc_bridge.h"
#include "daemon/bridge_executor.h"
#include "daemon/dvagent_service.h"
#include "daemon/event_dispatcher.h"
#include "daemon/instance_monitor.h"
#include "daemon/kernel_channel.h"

namespace daemon_rt {

// Owns the resident CoreLib host (DsccBridge + BackendClient), the gRPC service
// and the server listening on a Unix domain socket. CoreLib's CoreDaemon drives
// the periodic ~10s sync on its own engine thread, so the main thread may block
// in Wait() without a Qt main event loop.
class DvAgentDaemon {
 public:
  DvAgentDaemon();
  ~DvAgentDaemon();

  DvAgentDaemon(const DvAgentDaemon&) = delete;
  DvAgentDaemon& operator=(const DvAgentDaemon&) = delete;

  // Acquires the single-instance lock, restores any persisted session, binds
  // the UDS at socket_path (parent dir created; file chmod 0600) and starts the
  // gRPC server. Returns false with *error set on failure.
  bool Start(const std::string& socket_path, std::string* error);

  // Blocks until the server is shut down.
  void Wait();

  // Stops the gRPC server (drains in-flight RPCs). Safe to call from a signal
  // handler thread.
  void Stop();

 private:
  // Order matters for teardown: server first (drains RPCs), then the bridge
  // (engine thread) via the executor, then the executor thread, all before the
  // members are destroyed.
  BridgeExecutor executor_;
  InstanceMonitor monitor_;
  EventDispatcher dispatcher_;
  KernelChannel kernel_;
  std::unique_ptr<bridge::DsccBridge> bridge_;
  std::unique_ptr<bridge::BackendClient> backend_;
  std::unique_ptr<DvAgentServiceImpl> service_;
  std::unique_ptr<grpc::Server> server_;
  std::string socket_path_;
  int lock_fd_ = -1;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_DVAGENT_DAEMON_H_
