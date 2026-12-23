#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_DSCC_BRIDGE_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_DSCC_BRIDGE_H_

#include <QList>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>

#include "bridge/session_store.h"
#include "dscc/core/interface/user_assets.h"

namespace bridge {

// 一次异步操作的结果。error 为面向用户的中文文本。
struct OpResult {
  bool ok = false;
  QString error;
};

// CoreLib Soketi 实时推送或后台增量同步落库后的轻量变更通知。
struct DataChangeNotification {
  QString kind;          // "message" 或 "data_updated"
  QString event_type;    // 如 "MSG_CREATE_INSTANCE"，普通更新为空
  QString message_code;  // kind == "message" 时填充
  QString message;       // kind == "message" 时填充
};

// CLI 的 Bridge 层：与桌面客户端 DsccBridge 同职责，把 DSCC-SDK 的异步
// 信号模型适配成命令行的同步调用。每次 dv 进程内：
//   InitializeApp() -> StartUserSession(session) -> [SyncData()] -> 查询/操作
// 查询直接读 SDK 的本地缓存库；操作提交 Handle 并阻塞等待对应 operation_id
// 的成功/失败信号（带超时）。
class DsccBridge {
 public:
  // 不冻结环境：元数据库/数据根/服务端地址在使用时（InitializeApp /
  // StartUserSession）实时从 app_paths / cli_config 解析，使守护进程跟随
  // `dv config use` 写入的 config.ini 切换环境，无需重启。
  DsccBridge();
  ~DsccBridge();

  DsccBridge(const DsccBridge&) = delete;
  DsccBridge& operator=(const DsccBridge&) = delete;

  // 进程级初始化：注入服务端点（SSO/OpenBao）、核心日志路径、信任服务器。
  bool InitializeApp(QString* error = nullptr);

  // 以当前登录用户初始化 UserAssets（解析域库凭证、启动执行引擎）。
  // auth_failed：失败原因是登录凭证被服务端拒绝（token 过期/无效），
  // 调用方据此提示重新登录而非报一般错误。
  bool StartUserSession(const Session& session, QString* error = nullptr,
                        bool* auth_failed = nullptr);
  void Shutdown();
  // 仅当已初始化、且其初始化时所用环境仍等于当前 config.ini 选定的环境时才算就绪。
  // 环境一旦切换（loaded_env_ != 当前环境），返回 false，迫使调用方按新环境重建会话。
  bool Ready() const;

  // 注册 Soketi 推送与后台同步变更回调（在 BridgeExecutor 所在 Qt 线程回调）。
  using DataChangeFn = std::function<void(const DataChangeNotification&)>;
  void SetDataChangeCallback(DataChangeFn cb);

  // 主动触发一轮数据同步并等待完成（尽力而为；超时返回 false，调用方可
  // 继续使用本地缓存数据）。
  bool SyncData(int timeout_ms = kSyncTimeoutMs);

  // ---- 查询（读 SDK 本地缓存库）----
  QList<dscc::DomainInfo> ListDomains() const;
  std::optional<dscc::DomainInfo> DetailDomain(const QString& domain_code) const;
  // 按 安全域编号 查找安全域（名称可能重复、公钥不便输入，均不再支持）。
  std::optional<dscc::DomainInfo> FindDomainByIdentifier(const QString& identifier) const;
  QList<dscc::InstanceInfo> ListInstances(const QString& domain_code) const;
  std::optional<dscc::InstanceInfo> DetailInstance(const QString& instance_code) const;
  QList<dscc::AuditInfo> ListAudits(const QString& domain_code, uint32_t apply_type) const;
  QList<dscc::MessageInfo> ListMessages() const;
  std::optional<dscc::VisibleUserInfo> DetailVisibleUser(const QString& auth_user_id) const;

  // ---- 操作（阻塞等待信号）----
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

  // ---- 实例操作（阻塞等待信号）----
  // storage_mode selects disk_partition (--disk, encrypted device) or directory_path
  // (--path, local access control only, no encryption). Core validates the pairing.
  // Never put a directory in disk_partition. Authorization is identical for both modes.
  OpResult CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                          qint64 expire_date_ms, QString* instance_code_out = nullptr);
  // 同上，但随实例下发的白名单被钉在一条命令行上。argv_spec 为空即等价于上面
  // 那个重载（见 dscc/core/interface/user_assets.h 的 ArgvWhitelistSpec）。
  OpResult CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                          qint64 expire_date_ms, const dscc::ArgvWhitelistSpec& argv_spec,
                          QString* instance_code_out);
  OpResult StartInstance(const QString& instance_code);
  // 恢复"运行中"实例的实机状态（重挂载 LUKS + 重注册内核域），机器重启后
  // 自愈用。幂等：挂载完好时不动任何东西。成功时 *domain_id_out 为当前生效
  // 的内核域 id（重挂载后是新分配值，挂载完好时是 extra 里已存值）。
  OpResult RecoverInstance(const QString& instance_code, int* domain_id_out = nullptr);
  OpResult DeleteInstance(const QString& instance_code);
  // expire_date_ms：申请的授权截止时刻（epoch 毫秒），0 = 永久。后端记录，提交内核
  // 时再从后端取回；本地不保存任何用于判定的时限状态。
  OpResult AddWhitelistToInstance(const QString& instance_code, const QString& file_path,
                                  qint64 expire_date_ms);
  // 细粒度形式：file_path 仍是可执行文件，argv_spec 把授权钉在它可以被怎样启动
  // 上。argv_spec 为空即等价于上面那个重载。
  // apply_reason 是申请人自己写的理由，审核人连同命令行一起看到；空则沿用后端
  // 原本收到的通用文案。
  OpResult AddWhitelistToInstance(const QString& instance_code, const QString& file_path,
                                  qint64 expire_date_ms, const dscc::ArgvWhitelistSpec& argv_spec,
                                  const QString& apply_reason = QString());
  OpResult RemoveWhitelistFromInstance(const QString& instance_code, const QString& file_code);
  // 导出申请没有时限：后端对 applyType=2 不存任何截止时刻，审核通过即永久有效。
  OpResult ExportFileFromInstance(const QString& instance_code, const QString& file_path,
                                  const QString& apply_reason = QString());

  // progress(processed_bytes, total_bytes)，total 为 0 时未知。
  using ProgressFn = std::function<void(quint64, quint64)>;
  OpResult EncryptFile(const QString& src_file, const QString& dst_file, const QString& public_key,
                       const ProgressFn& progress = nullptr);
  // 导入文件（.sealed 自动解密）。带进度回调，仿 EncryptFile。
  OpResult ImportFileToInstance(const QString& instance_code, const QString& file_path,
                                const ProgressFn& progress = nullptr);

  // ---- 本地操作流水 ----
  //
  // 直接透传给 CoreLib（dscc/core/db/table/record_ops.h）：流水与安全域/实例
  // 同住一个 domain.db，schema、迁移与加密凭据都归 CoreLib，客户端不再自建库。
  // 因此这些调用与其它查询一样是**线程亲和**的，必须经 BridgeExecutor 进入。
  //
  // 会话未就绪时写入静默失败、读取返回空：流水记不上不该让加密或传输本身失败。
  bool AddEncryptRecord(const dscc::EncryptRecordInfo& record);
  QList<dscc::EncryptRecordInfo> ListEncryptRecords(const QString& domain_code, int limit) const;
  bool UpsertTransferRecord(const dscc::TransferRecordInfo& record);
  QList<dscc::TransferRecordInfo> ListTransferRecords(int limit) const;
  bool DeleteTransferRecord(qint64 id);

  // ---- 隐藏维护：读取加密的本地域数据库 (domain.db) ----
  // domain.db 由 WCDB 加密，凭证仅由 CoreLib 在初始化时经 OpenBao 解出并保持
  // DomainDb 打开。这里直接复用那条已解密的活动句柄 dump 原始表，供 `dv db` 排障，
  // 无需重新解析凭证。会话未就绪时返回空/false。
  QStringList ListDbTables();
  bool ShowDbTable(const QString& table, QStringList* columns, QList<QStringList>* rows);

  static constexpr int kSyncTimeoutMs = 20 * 1000;
  static constexpr int kOpTimeoutMs = 120 * 1000;

 private:
  std::unique_ptr<dscc::UserAssets> assets_;
  // assets_ 初始化时所处的环境 id（test/prod）。用于 Ready() 检测环境切换。
  QString loaded_env_;
  DataChangeFn data_change_cb_;
};

// 与 dscc/core/db/table/domain_ops.h 中的取值保持一致（该头依赖 WCDB，
// CLI 不直接包含）。
constexpr uint32_t kDomainStatusClosed = 0;
constexpr uint32_t kDomainStatusRunning = 1;
constexpr uint32_t kDomainSyncStatusFailed = 3;

// 实例状态取值与后端 DomainEnum 一致：0 待审核 / 1 已授权 / 2 已拒绝 / 3 运行中 / 4 已结束 / 5
// 已暂停 / 6 已过期。
constexpr uint32_t kInstanceStatusPending = 0;
constexpr uint32_t kInstanceStatusApproved = 1;
constexpr uint32_t kInstanceStatusRejected = 2;
constexpr uint32_t kInstanceStatusRunning = 3;
constexpr uint32_t kInstanceStatusEnded = 4;
constexpr uint32_t kInstanceStatusPaused = 5;
constexpr uint32_t kInstanceStatusExpired = 6;

// 审核申请类型，与桌面端 loadAudits 的 applyType 一致。
constexpr uint32_t kApplyTypeWhitelist = 1;
constexpr uint32_t kApplyTypeExport = 2;

// ---- 显示文本辅助 ----
QString NotificationText(const dscc::Notification& notification, const QString& fallback);
QString FormatTimestamp(uint64_t timestamp);  // 秒或毫秒时间戳 -> 本地时间文本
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
QString AuditStatusText(uint32_t status);
QString PayerText(int pay_type);

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_DSCC_BRIDGE_H_
