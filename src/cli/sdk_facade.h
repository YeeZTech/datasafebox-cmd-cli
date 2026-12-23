#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_SDK_FACADE_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_SDK_FACADE_H_

// Thin-client gRPC facade for `dv`. Declares plain mirrors of the dscc::*
// data structs, bridge::OpResult, display helpers, and the gRPC-backed
// bridge::DsccBridge client without linking CoreLib.

#include <QList>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

#include "bridge/session_store.h"

namespace bridge {

// 实例数据卷相对这台机器的位置，由守护进程判定后随 InstanceInfo 下发
// （见 src/daemon/instance_locality.h，取值必须与那里的枚举一致）。
constexpr int kInstanceLocalityAvailable = 0;         // 卷在本机，可以挂载
constexpr int kInstanceLocalityDeviceMissing = 1;     // 记录了这块盘，但设备不在
constexpr int kInstanceLocalityNotOnThisMachine = 2;  // 本机从无此卷的绑定记录

}  // namespace bridge

namespace dscc {

struct VisibleUserInfo {
  QString account;
  QString auth_user_id;
  QString auth_user_name;
  QString display_name;
};

struct DomainInfo {
  QString domain_code;
  QString domain_name;
  QString domain_pub_key;
  QString domain_pri_key;
  QString remarks;
  int pay_type = 0;
  // 安全域类型(1-用户安全域 2-典枢安全域)，与后端 domainType 一致；缺省 1。
  uint32_t domain_type = 1;
  QList<VisibleUserInfo> visible_users;
  uint32_t domain_status = 0;
  uint32_t sync_status = 0;
  uint32_t is_archived = 0;
  QString creator_user_id;
  QString creator_user_name;
  QString creator_display_name;
  uint64_t created_at = 0;
  uint64_t updated_at = 0;
  // 同 InstanceInfo：由守护进程统一算好下发。
  bool can_manage = false;
  QString creator_name;
};

// dscc::ArgvWhitelistSpec 的镜像（细粒度应用白名单）。只按可执行文件授权对
// 解释器来说不成其为身份：批了 /usr/bin/python3 就等于批了它能跑的任何脚本，
// java -jar / node / bash / perl 同理。这里把授权收紧到一条命令行，并点名
// 哪几个参数是文件、其内容要一并按哈希锁定。与解释器无关：由下发方点名。
// 对应内核 struct trammel_ioctl_add_proc_argv_whitelist。
struct ArgvWhitelistSpec {
  enum MatchMode {
    kMatchExact = 0,   // argv 逐项全等
    kMatchPrefix = 1,  // 前缀一致即可，进程可以再追加参数
  };

  // 与进程实际传的一致，含 argv[0]。为空表示不带 argv 约束，即旧的按路径授权。
  QStringList argv;
  int match_mode = kMatchExact;
  // argv 中"这一项是文件"的下标。必须是绝对路径：内核侧没有调用方的工作目录。
  QList<int> arg_file_indexes;

  bool IsEmpty() const { return argv.isEmpty(); }
};

struct InstanceApplyFileInfo {
  QString file_name;
  QString file_path;
  QString file_code;
  QString file_hash;
  uint64_t file_size = 0;
  int is_master = -1;
  // 细粒度条目才有；按路径授权的条目为空。argv 本身不出本机（file_path 也不），
  // 后端存的、审核人签的是命令行那一行的哈希。
  ArgvWhitelistSpec argv_spec;
};

enum class InstanceStorageMode : uint32_t {
  kEncryptedDevice = 0,
  kDirectory = 1,
};

struct InstanceInfo {
  QString instance_code;
  QString domain_code;
  QString instance_name;
  int total_run_time = 0;
  QString volumn_id;
  uint64_t volumn_size = 0;
  QString disk_partition;
  QString creator_user_id;
  uint32_t instance_status = 0;
  uint32_t sync_status = 0;
  uint64_t created_at = 0;
  QList<InstanceApplyFileInfo> instance_apply_files;
  int domain_id = 0;
  // 实例授权截止时刻（服务端时钟，epoch 毫秒），0 = 永久。仅用于展示。
  uint64_t expire_at = 0;
  // 以下三项由守护进程算好下发，瘦客户端不再自行推导（见 proto 注释）：
  // 根路径由 CoreLib 给出；mounted 仅指自有 mapper 挂载，目录模式始终 false；
  // can_manage 是"当前用户是不是创建者"的统一口径。
  QString mount_point;
  bool mounted = false;
  bool can_manage = false;
  // 创建者的可展示名称（认证名>显示名>账号，兜底为 auth_user_id）。
  QString creator_name;
  // 数据卷在不在这台机器上（kInstanceLocality* 取值）。与 mounted 正交：
  // mounted 说"挂上了没有"，locality 说"能不能挂"。
  int locality = bridge::kInstanceLocalityAvailable;
  InstanceStorageMode storage_mode = InstanceStorageMode::kEncryptedDevice;
  QString directory_path;
  bool access_active = false;
  bool directory_available = false;
};

struct AuditInfo {
  QString apply_code;
  QString applicant_user_id;
  QString file_code;
  QString file_name;
  QString file_hash;
  uint64_t file_size = 0;
  uint32_t status = 0;
  uint64_t created_at = 0;
  QString instance_code;
  // 白名单/导出条目的到期时刻（服务端时钟，epoch 毫秒），0 = 永久。仅用于展示。
  uint64_t expire_at = 0;
  // 一条白名单申请会展开成多行：主程序、命令行本身、被内容锁定的参数文件、
  // ldd 依赖。想「一条申请一行」的调用方按这个标志挑主程序行。
  bool is_master = false;
  QString apply_reason;
  QString reject_reason;
};

struct MessageInfo {
  QString recipient;
  QString message_code;
  QString content;
  uint32_t type = 0;
  uint64_t time = 0;
  uint32_t read_status = 0;
  uint64_t created_at = 0;
};

}  // namespace dscc

namespace bridge {

struct OpResult {
  bool ok = false;
  QString error;
  // 守护进程 StatusReply.code（0 ok；1 一般错误；2 参数；3 未登录/登录过期；
  // 4 权限；5 未找到；6 重名；7 状态非法），命令层据此映射退出码。
  int code = 0;
};

// Raw dump of one table from the encrypted local domain DB (for `dv db show`).
struct DbTableContent {
  QStringList columns;
  QList<QStringList> rows;
};

// One kernel interception event delivered to `dv events` / `dv instance monitor`.
struct EventInfo {
  int type = 0;  // 0 file-open-deny, 1 export-block, 2 net, 3 ipc, 4 ptrace
  uint32_t pid = 0;
  uint32_t tgid = 0;
  int domain_id = -1;
  bool is_read = false;
  uint64_t timestamp = 0;
  QString exec_path;
  QString file_path;
  // 保活帧：其余字段均无意义，不可当成一次真实拦截展示给用户。订阅方拿它来做
  // 两件事——确认链路活着，以及借这次"有东西要写"的机会探测下游是否已断开。
  bool heartbeat = false;
};

struct InstanceStatusInfo {
  QString instance_code;
  int domain_id = 0;
  QString mount_point;
  int state = 0;  // 0 stopped, 1 running
  uint64_t last_event_ts = 0;
  // 语义同 EventInfo::heartbeat。注意状态字段仍然有效，只是这一帧由心跳驱动
  // 而非状态变化驱动，UI 不必据此重绘。
  bool heartbeat = false;
};

struct DataChangeInfo {
  QString kind;        // "message" | "data_updated"
  QString event_type;  // 如 "MSG_CREATE_INSTANCE"
  QString message_code;
  QString message;
  bool heartbeat = false;  // 同 EventInfo::heartbeat
};

// ---- 服务端文件浏览（Web 端的文件/磁盘选择器）----
// 选的是**守护进程所在主机**上的文件：加密/导入/白名单都按绝对路径工作，而浏览器
// 的 <input type=file> 只拿得到文件名。
struct DirEntryInfo {
  QString name;
  QString path;  // realpath 之后的绝对路径
  bool is_dir = false;
  bool is_symlink = false;
  quint64 size = 0;
  quint64 modified_at = 0;  // epoch 秒
  bool readable = false;
};

struct DirListing {
  QString path;    // 实际列出的规范路径
  QString parent;  // 已在 / 时为空
  QList<DirEntryInfo> entries;
  bool truncated = false;  // 命中条数上限，列表不完整
};

struct BlockDeviceInfo {
  QString path;  // /dev/sdb1
  QString name;
  quint64 size_bytes = 0;
  QString fs_type;
  QString label;
  QString model;
  QString mount_point;
  bool removable = false;
  bool eligible = false;  // 满足 `dv instance create --disk` 的条件
  QString ineligible_reason;
};

// ---- 后台点对点文件传输 ----
// 一次传输过程中的最新状态。stage 与 room_code 在每一帧都重复携带，便于中途接入
// 的订阅者（SSE 重连的浏览器）立刻取回取件码。
struct TransferUpdate {
  int stage = 0;      // 0 申请取件码 1 等待对端 2 建连 3 传输中 4 结束
  int direction = 1;  // 1 发送，2 接收（同 dscc::kTransferDirection*）
  QString room_code;
  QString file_name;
  quint64 processed = 0;
  quint64 total = 0;
  // 仅接收：实际落盘的绝对路径。收完之前为空。
  QString file_path;
};

// 仍在进行中的一次传输（守护进程内 TransferManager 的快照）。
struct ActiveTransferInfo {
  QString transfer_id;
  int direction = 1;  // 1 发送，2 接收
  QString file_path;
  QString file_name;
  QString room_code;
  QString domain_code;
  QString output_dir;  // 仅接收：落盘目录
  int stage = 0;
  quint64 processed = 0;
  quint64 total = 0;
  qint64 started_at = 0;  // epoch 秒
};

// ---- 本地操作记录 ----
struct EncryptRecordInfo {
  qint64 id = 0;
  QString domain_code;
  QString src_path;
  QString dst_path;
  quint64 size = 0;
  qint64 created_at = 0;  // epoch 秒
  bool ok = false;
  QString error;
};

struct TransferRecordInfo {
  qint64 id = 0;
  QString transfer_id;
  int direction = 0;  // 1 发送，2 接收
  QString file_path;
  QString file_name;
  quint64 size = 0;
  quint64 bytes = 0;
  QString room_code;
  QString domain_code;
  QString instance_code;
  qint64 started_at = 0;
  qint64 finished_at = 0;  // 0 = 未结束
  int status = 0;          // 0 进行中，1 成功，2 失败，3 已取消
  QString error;
};

// 守护进程当前持有的登录身份（WhoAmI RPC 的非敏感部分，不含 token）。
// 守护进程是单一全局会话：任何一次 Login 都会顶替它当前的身份。可视化网关据此
// 校验"浏览器 cookie 声称的身份"与"守护进程实际身份"是否一致，避免会话被顶替
// 后仍以他人身份执行操作。user_id 为空表示守护进程可达但尚无登录会话。
struct DaemonIdentity {
  QString user_id;
  QString user_name;
  QString display_name;
  QString login_time;
  // 守护进程当前生效的环境（"test"/"prod"）。未登录时同样有效。
  QString env;
  // 会话存在但 token 已过期。user_id 仍会填充，调用方据此区分"尚无会话"
  // 与"会话已过期"。
  bool expired = false;
};

// 守护进程套接字路径：DV_AGENT_SOCKET 优先，否则 /run/dvagent/dvagent.sock。
// 与 DsccBridge 默认构造时连的是同一个地址。
std::string DaemonSocketPath();

// gRPC client for dvagentd. Mirrors the former in-process DsccBridge API so the
// command layer is unchanged. Lifecycle methods are benign (the daemon owns the
// session and periodic sync); login is pushed to the daemon via Login().
class DsccBridge {
 public:
  explicit DsccBridge(const QString& socket_path = QString());
  ~DsccBridge();

  DsccBridge(const DsccBridge&) = delete;
  DsccBridge& operator=(const DsccBridge&) = delete;

  // Lifecycle (kept for source-compat with PrepareRuntime; the daemon does the
  // real work). InitializeApp/StartUserSession/SyncData are no-ops returning
  // true; Ready() reflects whether a local session exists.
  bool InitializeApp(QString* error = nullptr);
  bool StartUserSession(const Session& session, QString* error = nullptr);
  void Shutdown();
  bool Ready() const;
  bool SyncData(int timeout_ms = kSyncTimeoutMs);

  // Hands the locally-completed login session to the daemon (Login RPC).
  bool Login(const Session& session, QString* error = nullptr);
  // Tells the daemon to drop its in-memory session (Logout RPC).
  bool Logout(QString* error = nullptr);
  // True if the daemon answers (a cheap WhoAmI). Lets the command layer fail
  // fast with "daemon unreachable" instead of silently empty query results.
  bool Ping(QString* error = nullptr);
  // 守护进程当前的登录身份。nullopt 表示守护进程不可达；返回值 user_id 为空表示
  // 守护进程可达但未登录。供网关做身份一致性校验（见 DaemonIdentity 注释）。
  std::optional<DaemonIdentity> WhoAmI(QString* error = nullptr) const;
  // Asks the daemon to validate/lazily start the user session (EnsureSession
  // RPC). code=3 means the token is missing or expired -> the command layer
  // prompts a re-login before running any business RPC.
  OpResult EnsureSession() const;

  // ---- queries ----
  // `status` (optional) receives the daemon's StatusReply / transport error so
  // callers can distinguish "really empty" from "query failed" instead of
  // silently rendering an empty list.
  QList<dscc::DomainInfo> ListDomains(OpResult* status = nullptr) const;
  std::optional<dscc::DomainInfo> DetailDomain(const QString& domain_code) const;
  // 仅按安全域编号解析（名称可能重复、公钥不便输入，均不再支持）。
  std::optional<dscc::DomainInfo> FindDomainByIdentifier(const QString& identifier) const;
  QList<dscc::InstanceInfo> ListInstances(const QString& domain_code,
                                          OpResult* status = nullptr) const;
  std::optional<dscc::InstanceInfo> DetailInstance(const QString& instance_code) const;
  QList<dscc::AuditInfo> ListAudits(const QString& domain_code, uint32_t apply_type,
                                    OpResult* status = nullptr) const;
  QList<dscc::MessageInfo> ListMessages(OpResult* status = nullptr) const;
  std::optional<dscc::VisibleUserInfo> DetailVisibleUser(const QString& auth_user_id) const;

  // ---- db (hidden maintenance: inspect the encrypted local domain DB) ----
  // The daemon owns the cipher credential and the open DB; these proxy the dump
  // over gRPC. ShowDbTable returns nullopt when the table is missing/unreadable.
  QStringList ListDbTables(OpResult* status = nullptr) const;
  std::optional<DbTableContent> ShowDbTable(const QString& table) const;

  // ---- operations ----
  OpResult CreateDomain(const dscc::DomainInfo& info, QString* domain_code_out = nullptr);
  OpResult UpdateDomainDesc(const QString& domain_code, const QString& desc);
  OpResult CloseDomain(const QString& domain_code);
  OpResult DeleteDomain(const QString& domain_code);
  OpResult ArchiveDomain(const QString& domain_code);
  OpResult UnarchiveDomain(const QString& domain_code);
  OpResult AddUserToDomain(const QString& domain_code, const QString& user_id);
  OpResult RemoveUserFromDomain(const QString& domain_code, const QString& user_id);
  OpResult AuditRequest(const QString& audit_code, const QString& file_code, bool approved,
                        const QString& reason);
  OpResult AuditInstanceRequest(const QString& instance_code, bool approved);
  OpResult ReadMessage(const QString& message_code);
  OpResult ReadAllMessages();
  OpResult DeleteMessage(const QString& message_code);

  OpResult CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                          qint64 expire_date_ms, QString* instance_code_out = nullptr);
  // 同上，但随实例下发的白名单被钉在一条命令行上（见 ArgvWhitelistSpec）。
  OpResult CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                          qint64 expire_date_ms, const dscc::ArgvWhitelistSpec& argv_spec,
                          QString* instance_code_out);
  OpResult StartInstance(const QString& instance_code);
  OpResult DeleteInstance(const QString& instance_code);
  // expire_date_ms：申请的授权截止时刻（epoch 毫秒），0 = 永久。后端记录，提交内核
  // 时再从后端取回；本地不保存任何用于判定的时限状态。
  OpResult AddWhitelistToInstance(const QString& instance_code, const QString& file_path,
                                  qint64 expire_date_ms);
  // 细粒度形式：file_path 仍是可执行文件，argv_spec 把授权钉在它可以被怎样启动上。
  // apply_reason 是申请人自己写的理由，审核人连同命令行一起看到；空则沿用后端
  // 原本收到的通用文案。
  OpResult AddWhitelistToInstance(const QString& instance_code, const QString& file_path,
                                  qint64 expire_date_ms, const dscc::ArgvWhitelistSpec& argv_spec,
                                  const QString& apply_reason = QString());
  OpResult RemoveWhitelistFromInstance(const QString& instance_code, const QString& file_code);
  // 导出申请没有时限：后端对 applyType=2 不存任何截止时刻，审核通过即永久有效。
  OpResult ExportFileFromInstance(const QString& instance_code, const QString& file_path,
                                  const QString& apply_reason = QString());

  using ProgressFn = std::function<void(quint64, quint64)>;
  // dst_file 可留空：此时由守护进程按源文件目录 + `.sealed`（重名则 ` (N).sealed`）
  // 推导，并把实际落盘路径写入 result_path。只有守护进程能 stat 目标目录，调用方
  // （尤其是浏览器和 dvwebd）无从判断重名，故推导必须在那一侧完成。
  // domain_code 仅用于将本地加密流水记录归属到对应安全域，不参与加密本身。
  // 不传就写不进流水的 domain_code 列，而安全域详情页的「已加密文件」正是按它
  // 过滤的——那样这个列表对任何一次加密都是空的。
  OpResult EncryptFile(const QString& src_file, const QString& dst_file, const QString& public_key,
                       const QString& domain_code = QString(), const ProgressFn& progress = nullptr,
                       QString* result_path = nullptr);
  OpResult ImportFileToInstance(const QString& instance_code, const QString& file_path,
                                const ProgressFn& progress = nullptr);

  // ---- realtime streams (return when the callback returns false or the stream
  // ends). Used by `dv events` and `dv instance monitor`. ----
  bool StreamEvents(int domain_filter, const std::function<bool(const EventInfo&)>& on_event,
                    QString* error = nullptr);
  bool StreamInstanceStatus(const QString& instance_code,
                            const std::function<bool(const InstanceStatusInfo&)>& on_status,
                            QString* error = nullptr);
  bool StreamDataChanges(const std::function<bool(const DataChangeInfo&)>& on_change,
                         QString* error = nullptr);

  // ---- 后台点对点文件传输 ----
  //
  // 传输的生命周期归守护进程内的 TransferManager，不绑定在任何一次 RPC 上：
  // StartTransfer 立即返回 transfer_id；WatchTransfer 只是挂上去看，断开**不会**
  // 中止传输（取件码有效期 1 小时，对方随时可能来取）。中止只能显式 CancelTransfer。
  OpResult StartTransfer(const QString& file_path, const QString& domain_code,
                         QString* transfer_id);
  // 取件。语义与 StartTransfer 完全一致，之后的 Watch/Cancel/ListActive 也共用。
  // 只有 Web 端走这条：`dv transfer recv` 仍在自己的进程内直连（落盘文件属调用
  // 用户而非 root）。output_dir 为空时由守护进程退回自己的 HOME。
  OpResult StartReceive(const QString& room_code, const QString& output_dir, QString* transfer_id);
  // on_update 返回 false 即停止观察（内部走 ctx.TryCancel()，约定同 StreamEvents）。
  // 刻意**不设 deadline**：等对方输入取件码本就可能花上几分钟。
  // result_path 接收取件任务的落盘路径（同 EncryptFile 的同名出参）；发送任务恒为空。
  using TransferFn = std::function<bool(const TransferUpdate&)>;
  OpResult WatchTransfer(const QString& transfer_id, const TransferFn& on_update,
                         QString* result_path = nullptr);
  OpResult CancelTransfer(const QString& transfer_id);
  QList<ActiveTransferInfo> ListActiveTransfers(OpResult* status = nullptr) const;

  // ---- 本地操作记录 ----
  QList<EncryptRecordInfo> ListEncryptRecords(const QString& domain_code, int limit,
                                              OpResult* status = nullptr) const;
  QList<TransferRecordInfo> ListTransferRecords(int limit, OpResult* status = nullptr) const;
  OpResult DeleteTransferRecord(qint64 id);
  // 供 `dv transfer recv` 回填接收端流水：取件在 dv 进程内完成、不经守护进程，
  // 后者无从知晓这次传输，只能由 dv 事后上报。
  OpResult RecordTransfer(const QString& file_path, const QString& file_name, quint64 size,
                          const QString& room_code, const QString& instance_code, bool ok,
                          const QString& error);

  // ---- 服务端文件浏览 ----
  // 查询失败与"确实为空"必须可区分，故沿用可选 OpResult* 出参的约定。
  std::optional<DirListing> ListDirectory(const QString& path, bool show_hidden, bool dirs_only,
                                          const QString& name_filter,
                                          OpResult* status = nullptr) const;
  QList<BlockDeviceInfo> ListBlockDevices(OpResult* status = nullptr) const;

  // 路径 -> 它落在哪个实例上。判定由守护进程按 CoreLib 的挂载命名约定完成，
  // 客户端不再自己解析 /proc/self/mountinfo、也不再用 "/mnt/" 前缀反推。
  struct PathResolution {
    QString canonical_path;
    QString instance_code;  // 空 = 与实例布局无关
    QString mount_point;
    bool mounted = false;
    bool is_mount_root = false;
  };
  std::optional<PathResolution> ResolvePath(const QString& path, OpResult* status = nullptr) const;

  // 在守护进程侧解析并校验细粒度白名单命令行（与 dvagentd 同文件视图，避免
  // dvwebd 受 ProtectHome/PrivateTmp 限制漏锁 /root 或宿主 /tmp 下的脚本）。
  struct ArgvWhitelistResolveInput {
    std::vector<std::string> argv;
    bool allow_extra_args = false;
    std::vector<int> file_indexes;
    std::vector<int> no_file_indexes;
    std::string exec_path_override;
  };
  struct ArgvWhitelistResolution {
    std::string exec_path;
    dscc::ArgvWhitelistSpec spec;
    QList<int> auto_detected_file_indexes;
    QList<int> relative_path_indexes;
  };
  std::optional<ArgvWhitelistResolution> ResolveArgvWhitelist(
      const ArgvWhitelistResolveInput& input, OpResult* status = nullptr) const;

  static constexpr int kSyncTimeoutMs = 20 * 1000;
  static constexpr int kOpTimeoutMs = 120 * 1000;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// 与 dscc OpTask 状态取值一致。
constexpr uint32_t kDomainStatusClosed = 0;
constexpr uint32_t kDomainStatusRunning = 1;
constexpr uint32_t kDomainSyncStatusFailed = 3;
constexpr uint32_t kInstanceStatusPending = 0;
constexpr uint32_t kInstanceStatusApproved = 1;
constexpr uint32_t kInstanceStatusRejected = 2;
constexpr uint32_t kInstanceStatusRunning = 3;
constexpr uint32_t kInstanceStatusEnded = 4;
constexpr uint32_t kInstanceStatusPaused = 5;
constexpr uint32_t kInstanceStatusExpired = 6;
constexpr uint32_t kApplyTypeWhitelist = 1;
constexpr uint32_t kApplyTypeExport = 2;
// 审核条目状态（AuditStatusText 的取值域）：0 待审核 / 1 已授权 / 2 已拒绝 / 3 已过期。
constexpr uint32_t kAuditStatusPending = 0;
constexpr uint32_t kAuditStatusApproved = 1;
constexpr uint32_t kAuditStatusRejected = 2;
constexpr uint32_t kAuditStatusExpired = 3;

// 安全域类型，与后端 domainType 一致：1-用户安全域 2-典枢安全域。
constexpr uint32_t kDomainTypeUser = 1;
constexpr uint32_t kDomainTypeDianshu = 2;

// ---- display helpers (operate on the mirror structs) ----
QString FormatTimestamp(uint64_t timestamp);
bool IsDomainCreateFailed(const dscc::DomainInfo& info);
bool IsDomainInactive(const dscc::DomainInfo& info);
QString DomainStatusText(const dscc::DomainInfo& info);
// 本地建了记录但同步后端失败的实例：编号仍是临时的 TMP_I 前缀，且 sync_status
// 为失败。与 IsDomainCreateFailed 同形，判定口径必须与 CoreLib 的
// OpTask::DeleteInstance 一致（它据此走"只删本地"）。
bool IsInstanceCreateFailed(const dscc::InstanceInfo& info);
// 取整条记录而不是状态码：创建失败要压过 instance_status，只传状态码的调用点
// 会漏掉这层判定。
QString InstanceStatusText(const dscc::InstanceInfo& info);
// 数据卷在本机，启动/加白名单/删除才有意义。同一账号在多台机器登录时，从别处
// 同步来的实例在本机既没有磁盘路径也没有卷。
bool IsInstanceLocallyAvailable(const dscc::InstanceInfo& info);
// locality 不可用时的原因文案（末尾不带句号，供调用方拼接）。可用时返回空串。
QString InstanceLocalityReasonText(const dscc::InstanceInfo& info);
// 本次创建是否会撞上一条**创建失败**的遗留记录：同名或同一块磁盘分区。
// `instances` 应为目标安全域下的实例列表。返回冲突的那条，没有则 nullopt。
//
// CLI 与 web 网关共用同一份判定：安全域的同名检查只写在了 CLI 里，网关漏掉，
// 于是浏览器能建出重名安全域——实例这边不重复那个分叉。
std::optional<dscc::InstanceInfo> FindCreateFailedConflict(
    const QList<dscc::InstanceInfo>& instances, const QString& instance_name,
    const QString& disk_partition);
QString AuditStatusText(uint32_t status);
QString PayerText(int pay_type);

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_SDK_FACADE_H_
