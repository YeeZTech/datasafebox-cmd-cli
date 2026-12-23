#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_DVAGENT_SERVICE_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_DVAGENT_SERVICE_H_

#include <mutex>

#include "bridge/backend_client.h"
#include "bridge/dscc_bridge.h"
#include "daemon/bridge_executor.h"
#include "daemon/event_dispatcher.h"
#include "daemon/instance_monitor.h"
#include "daemon/proto_convert.h"
#include "daemon/transfer_manager.h"
#include "dvagent.grpc.pb.h"

namespace daemon_rt {

// gRPC service implementation. Each unary handler serializes access to the
// CoreLib-backed bridge (DsccBridge is not safe for concurrent operations) and
// maps the result to a StatusReply: code 0 on success, 3 when no session is
// active, 1 otherwise; the localized Notification text goes into .message.
// Finer exit codes (4/5/6/7) are derived client-side from the returned data,
// keeping DaemonClient a drop-in for DsccBridge.
class DvAgentServiceImpl final : public dvagent::v1::DvAgent::Service {
 public:
  DvAgentServiceImpl(BridgeExecutor& executor, bridge::DsccBridge& bridge,
                     bridge::BackendClient& backend, EventDispatcher& dispatcher,
                     InstanceMonitor& monitor);

  // session
  grpc::Status Login(grpc::ServerContext*, const dvagent::v1::LoginRequest*,
                     dvagent::v1::LoginReply*) override;
  grpc::Status Logout(grpc::ServerContext*, const dvagent::v1::Empty*,
                      dvagent::v1::StatusReply*) override;
  grpc::Status WhoAmI(grpc::ServerContext*, const dvagent::v1::Empty*,
                      dvagent::v1::WhoAmIReply*) override;
  grpc::Status EnsureSession(grpc::ServerContext*, const dvagent::v1::Empty*,
                             dvagent::v1::StatusReply*) override;
  grpc::Status CheckArrears(grpc::ServerContext*, const dvagent::v1::Empty*,
                            dvagent::v1::StatusReply*) override;
  grpc::Status GetVisibleUser(grpc::ServerContext*, const dvagent::v1::UserRef*,
                              dvagent::v1::VisibleUserReply*) override;

  // domain
  grpc::Status ListDomains(grpc::ServerContext*, const dvagent::v1::ListDomainsRequest*,
                           dvagent::v1::DomainListReply*) override;
  grpc::Status GetDomain(grpc::ServerContext*, const dvagent::v1::DomainRef*,
                         dvagent::v1::DomainReply*) override;
  grpc::Status CreateDomain(grpc::ServerContext*, const dvagent::v1::CreateDomainRequest*,
                            dvagent::v1::DomainReply*) override;
  grpc::Status UpdateDomain(grpc::ServerContext*, const dvagent::v1::UpdateDomainRequest*,
                            dvagent::v1::StatusReply*) override;
  grpc::Status CloseDomain(grpc::ServerContext*, const dvagent::v1::DomainRef*,
                           dvagent::v1::StatusReply*) override;
  grpc::Status DeleteDomain(grpc::ServerContext*, const dvagent::v1::DomainRef*,
                            dvagent::v1::StatusReply*) override;
  grpc::Status ArchiveDomain(grpc::ServerContext*, const dvagent::v1::DomainRef*,
                             dvagent::v1::StatusReply*) override;
  grpc::Status UnarchiveDomain(grpc::ServerContext*, const dvagent::v1::DomainRef*,
                               dvagent::v1::StatusReply*) override;
  grpc::Status AddUserToDomain(grpc::ServerContext*, const dvagent::v1::DomainUserRequest*,
                               dvagent::v1::StatusReply*) override;
  grpc::Status RemoveUserFromDomain(grpc::ServerContext*, const dvagent::v1::DomainUserRequest*,
                                    dvagent::v1::StatusReply*) override;

  // instance
  grpc::Status ListInstances(grpc::ServerContext*, const dvagent::v1::ListInstancesRequest*,
                             dvagent::v1::InstanceListReply*) override;
  grpc::Status GetInstance(grpc::ServerContext*, const dvagent::v1::InstanceRef*,
                           dvagent::v1::InstanceReply*) override;
  grpc::Status CreateInstance(grpc::ServerContext*, const dvagent::v1::CreateInstanceRequest*,
                              dvagent::v1::InstanceReply*) override;
  grpc::Status StartInstance(grpc::ServerContext*, const dvagent::v1::InstanceRef*,
                             dvagent::v1::InstanceReply*) override;
  grpc::Status DeleteInstance(grpc::ServerContext*, const dvagent::v1::InstanceRef*,
                              dvagent::v1::StatusReply*) override;
  grpc::Status AddWhitelist(grpc::ServerContext*, const dvagent::v1::WhitelistRequest*,
                            dvagent::v1::StatusReply*) override;
  grpc::Status RemoveWhitelist(grpc::ServerContext*, const dvagent::v1::WhitelistRef*,
                               dvagent::v1::StatusReply*) override;

  // audit
  grpc::Status ListAudits(grpc::ServerContext*, const dvagent::v1::ListAuditsRequest*,
                          dvagent::v1::AuditListReply*) override;
  grpc::Status AuditRequest(grpc::ServerContext*, const dvagent::v1::AuditDecision*,
                            dvagent::v1::StatusReply*) override;
  grpc::Status AuditInstanceRequest(grpc::ServerContext*, const dvagent::v1::AuditInstanceDecision*,
                                    dvagent::v1::StatusReply*) override;

  // message
  grpc::Status ListMessages(grpc::ServerContext*, const dvagent::v1::Empty*,
                            dvagent::v1::MessageListReply*) override;
  grpc::Status ReadMessage(grpc::ServerContext*, const dvagent::v1::MessageRef*,
                           dvagent::v1::StatusReply*) override;
  grpc::Status ReadAllMessages(grpc::ServerContext*, const dvagent::v1::Empty*,
                               dvagent::v1::StatusReply*) override;
  grpc::Status DeleteMessage(grpc::ServerContext*, const dvagent::v1::MessageRef*,
                             dvagent::v1::StatusReply*) override;

  // streaming file transfer
  grpc::Status EncryptFile(grpc::ServerContext*, const dvagent::v1::EncryptFileRequest*,
                           grpc::ServerWriter<dvagent::v1::Progress>*) override;
  grpc::Status ImportFile(grpc::ServerContext*, const dvagent::v1::ImportRequest*,
                          grpc::ServerWriter<dvagent::v1::Progress>*) override;
  grpc::Status ExportFile(grpc::ServerContext*, const dvagent::v1::ExportRequest*,
                          grpc::ServerWriter<dvagent::v1::Progress>*) override;

  // realtime streams
  grpc::Status StreamEvents(grpc::ServerContext*, const dvagent::v1::StreamEventsRequest*,
                            grpc::ServerWriter<dvagent::v1::Event>*) override;
  grpc::Status StreamInstanceStatus(grpc::ServerContext*, const dvagent::v1::InstanceRef*,
                                    grpc::ServerWriter<dvagent::v1::InstanceStatus>*) override;
  grpc::Status StreamDataChanges(grpc::ServerContext*, const dvagent::v1::Empty*,
                                 grpc::ServerWriter<dvagent::v1::DataChangeEvent>*) override;

  // 后台文件传输。传输归 TransferManager 所有，不绑定在任何一次 RPC 上：
  // WatchTransfer 可反复挂载/断开，断开不会中止传输。
  // 发送端两个入口（dv / Web）都在这里；接收端只有 Web 走 StartReceive，
  // `dv transfer recv` 仍在自己的进程内直连（理由见 proto 的 StartReceive 注释）。
  grpc::Status StartTransfer(grpc::ServerContext*, const dvagent::v1::SendFileRequest*,
                             dvagent::v1::StartTransferReply*) override;
  grpc::Status StartReceive(grpc::ServerContext*, const dvagent::v1::RecvFileRequest*,
                            dvagent::v1::StartTransferReply*) override;
  grpc::Status WatchTransfer(grpc::ServerContext*, const dvagent::v1::TransferRef*,
                             grpc::ServerWriter<dvagent::v1::TransferProgress>*) override;
  grpc::Status CancelTransfer(grpc::ServerContext*, const dvagent::v1::TransferRef*,
                              dvagent::v1::StatusReply*) override;
  grpc::Status ListActiveTransfers(grpc::ServerContext*, const dvagent::v1::Empty*,
                                   dvagent::v1::ActiveTransferListReply*) override;

  // 本地操作记录（加密 / 传输流水）。
  grpc::Status ListEncryptRecords(grpc::ServerContext*,
                                  const dvagent::v1::ListEncryptRecordsRequest*,
                                  dvagent::v1::EncryptRecordListReply*) override;
  grpc::Status ListTransferRecords(grpc::ServerContext*,
                                   const dvagent::v1::ListTransferRecordsRequest*,
                                   dvagent::v1::TransferRecordListReply*) override;
  grpc::Status DeleteTransferRecord(grpc::ServerContext*, const dvagent::v1::TransferRecordRef*,
                                    dvagent::v1::StatusReply*) override;
  grpc::Status RecordTransfer(grpc::ServerContext*, const dvagent::v1::RecordTransferRequest*,
                              dvagent::v1::StatusReply*) override;

  // 服务端文件浏览（Web 端的文件/磁盘选择器）。
  grpc::Status ListDirectory(grpc::ServerContext*, const dvagent::v1::ListDirectoryRequest*,
                             dvagent::v1::ListDirectoryReply*) override;
  grpc::Status ListBlockDevices(grpc::ServerContext*, const dvagent::v1::Empty*,
                                dvagent::v1::BlockDeviceListReply*) override;
  grpc::Status ResolvePath(grpc::ServerContext*, const dvagent::v1::ResolvePathRequest*,
                           dvagent::v1::ResolvePathReply*) override;
  grpc::Status ResolveArgvWhitelist(grpc::ServerContext*,
                                    const dvagent::v1::ResolveArgvWhitelistRequest*,
                                    dvagent::v1::ResolveArgvWhitelistReply*) override;

  // db (hidden maintenance: dump the encrypted local domain DB)
  grpc::Status ListDbTables(grpc::ServerContext*, const dvagent::v1::Empty*,
                            dvagent::v1::DbTableListReply*) override;
  grpc::Status ShowDbTable(grpc::ServerContext*, const dvagent::v1::DbTableRef*,
                           dvagent::v1::DbTableReply*) override;

  // Restore a previously persisted session at daemon startup (best-effort).
  void RestoreSession();

  // TransferManager 的流水写入口（由守护进程装成 RecordSink）。负责把调用从传输
  // 工作线程切到 bridge 线程，并与其它 CoreLib 操作串行化。返回 false 表示没写进去
  // （无会话或库出错）——调用方只该记日志，不该据此改写传输结果。
  bool WriteTransferRecord(const TransferRecordUpdate& update);

 private:
  // Returns true and leaves the bridge ready when a session is active; on
  // failure fills `reply` with code 3 (not logged in) / 1 and returns false.
  bool EnsureSession(dvagent::v1::StatusReply* reply);

  // 要求实例的数据卷此刻就在本机（启动/加白名单/删除）。不在则填好 `reply`
  // 并返回 false。必须在 bridge 线程上调用。
  //
  // 实例记录由调用方查好传入，而不是这里再查一次：每个 RPC 都握着 op_mutex_ 且
  // 独占那条唯一的 bridge 线程，多一次 DetailInstance 就是把所有并发请求多堵一轮。
  // 记录不存在（DetailInstance 返回 nullopt）时调用方直接放行，把"未找到"留给下游报。
  bool EnsureInstanceLocal(const dscc::InstanceInfo& info, const std::string& action_text,
                           dvagent::v1::StatusReply* reply);

  // 安全域操作的内核门禁：trammel 模块未加载、版本过旧或不认可本进程时填好 `reply`
  // 并返回 false。先于 EnsureSession 调用，理由见定义处。
  bool EnsureKernelReady(dvagent::v1::StatusReply* reply);

  // 下发安全域/实例前的补充上下文（can_manage / creator_name / 挂载状态）。
  // 必须在 bridge 线程上调用：creator_name 的解析要读 CoreLib 的本地可见用户表。
  daemon_convert::FillContext MakeFillContext() const;

  // EnsureSession 中不依赖 bridge 的那一半：只读本地 session.json 并校验 token
  // 未过期，不初始化 UserAssets、不碰 WCDB。
  //
  // 给那些**不进 BridgeExecutor** 的处理器用（文件浏览、传输发送）：它们不触碰
  // CoreLib 状态，却仍是浏览器可达的接口，必须鉴权；而走 executor_ 会让它们排在
  // 一个可能长达数分钟的加密作业后面（op_mutex_ 全程持锁），文件选择器会直接卡死。
  static bool HasLiveSession(dvagent::v1::StatusReply* reply);

  // Re-establishes the on-machine state (LUKS mount + kernel domain) of the
  // current user's still-"running" instances after it was lost to a machine
  // reboot, and rebuilds their InstanceMonitor registration. Idempotent and
  // guarded by reconciled_ (one pass per bridge session; reset it before
  // calling to force a new pass). Must run on the bridge thread.
  void ReconcileRunningInstances();

  // Current-user local roots, including unavailable bindings. Bridge thread only.
  std::vector<dscc::storage::InstanceRootBinding> InstanceRootBindings();
  void UpdateCachedRoots(const std::vector<dscc::storage::InstanceRootBinding>& roots);
  void ClearCachedRoots();
  std::vector<dscc::storage::InstanceRootBinding> SnapshotDomainBindingsForCheck();
  bool IsPathInAnyDomain(const std::string& canonical_path,
                         const std::vector<dscc::storage::InstanceRootBinding>& bindings,
                         std::string* matched_instance = nullptr) const;

  BridgeExecutor& executor_;
  bridge::DsccBridge& bridge_;
  bridge::BackendClient& backend_;
  EventDispatcher& dispatcher_;
  InstanceMonitor& monitor_;
  std::mutex op_mutex_;
  mutable std::mutex roots_mutex_;
  std::vector<dscc::storage::InstanceRootBinding> cached_roots_;
  bool roots_initialized_ = false;
  bool reconciled_ = false;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_DVAGENT_SERVICE_H_
