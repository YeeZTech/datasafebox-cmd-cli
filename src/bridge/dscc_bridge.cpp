#include "bridge/dscc_bridge.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QMetaType>
#include <QTimer>

#include <WCDBCpp.h>

#include "bridge/app_paths.h"
#include "config/cli_config.h"
#include "dscc/core/db/domain_db.h"
#include "dscc/core/interface/app_assets.h"
#include "dscc/core/net/http/service_endpoints.h"
#include "telemetry/dscc_log_sink.h"
#include "telemetry/sentry_client.h"

namespace bridge {
namespace {

// 仅允许 [A-Za-z_][A-Za-z0-9_]* 作为表名，避免把外部输入拼进语句标识符。
bool IsSafeIdentifier(const std::string& name) {
  if (name.empty()) {
    return false;
  }
  auto is_alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  auto is_digit = [](char c) { return (c >= '0' && c <= '9'); };
  if (!(is_alpha(name.front()) || name.front() == '_')) {
    return false;
  }
  for (char c : name) {
    if (!(is_alpha(c) || is_digit(c) || c == '_')) {
      return false;
    }
  }
  return true;
}

// 把当前行第 index 列的值转成可显示文本（NULL/整数/浮点/文本/BLOB）。
QString ColumnValueAsString(WCDB::Handle& handle, int index) {
  switch (handle.getType(index)) {
    case WCDB::ColumnType::Null:
      return QStringLiteral("NULL");
    case WCDB::ColumnType::Integer:
      return QString::number(static_cast<qlonglong>(handle.getInteger(index)));
    case WCDB::ColumnType::Float:
      return QString::number(handle.getDouble(index));
    case WCDB::ColumnType::BLOB:
      return QStringLiteral("<BLOB %1 bytes>").arg(handle.getBLOB(index).size());
    case WCDB::ColumnType::Text:
    default:
      return QString::fromStdString(std::string(handle.getText(index)));
  }
}

void RegisterDsccMetaTypes() {
  static const bool registered = [] {
    qRegisterMetaType<dscc::Notification>("dscc::Notification");
    qRegisterMetaType<dscc::Notification>("Notification");
    qRegisterMetaType<quint64>("quint64");
    qRegisterMetaType<uint64_t>("uint64_t");
    qRegisterMetaType<uint32_t>("uint32_t");
    return true;
  }();
  Q_UNUSED(registered);
}

// 把一次 Handle 操作的信号等待收敛到一处：连接以 Context() 为接收上下文，
// 析构时随事件循环对象一起断开。
class OpWaiter {
 public:
  explicit OpWaiter(int timeout_ms) : timeout_ms_(timeout_ms) {}

  QObject* Context() { return &loop_; }

  void SetOperationId(uint32_t operation_id) { operation_id_ = operation_id; }
  bool Matches(uint32_t operation_id) const { return operation_id == operation_id_; }

  void Finish(bool ok, const QString& error = QString()) {
    result_.ok = ok;
    result_.error = error;
    done_ = true;
    loop_.quit();
  }

  // 长任务（如大文件加密）收到进度信号时调用，超时窗口重新计时。
  void Touch() {
    if (timer_.isActive()) {
      timer_.start(timeout_ms_);
    }
  }

  OpResult Exec() {
    timer_.setSingleShot(true);
    QObject::connect(&timer_, &QTimer::timeout, &loop_, [this]() {
      result_.ok = false;
      result_.error = QStringLiteral("操作超时，请稍后通过列表确认结果");
      loop_.quit();
    });
    timer_.start(timeout_ms_);
    if (!done_) {
      loop_.exec();
    }
    return result_;
  }

 private:
  QEventLoop loop_;
  QTimer timer_;
  int timeout_ms_;
  bool done_ = false;
  OpResult result_;
  uint32_t operation_id_ = 0;
};

OpResult NotReady() {
  return OpResult{false, QStringLiteral("用户会话未初始化，请先执行 dv auth login")};
}

}  // namespace

QString NotificationText(const dscc::Notification& notification, const QString& fallback) {
  QString message = notification.Localized().trimmed();
  if (message.isEmpty()) {
    message = notification.DefaultText().trimmed();
  }
  return message.isEmpty() ? fallback : message;
}

QString FormatTimestamp(uint64_t timestamp) {
  if (timestamp == 0) {
    return QStringLiteral("-");
  }
  const qint64 value = static_cast<qint64>(timestamp);
  QDateTime time = timestamp > 100000000000ULL ? QDateTime::fromMSecsSinceEpoch(value, Qt::UTC)
                                               : QDateTime::fromSecsSinceEpoch(value, Qt::UTC);
  // 转换为 UTC+8 时区
  time = time.addSecs(8 * 3600);
  return time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

bool IsDomainCreateFailed(const dscc::DomainInfo& info) {
  return info.sync_status == kDomainSyncStatusFailed &&
         info.domain_code.startsWith(QStringLiteral("TMP_D"));
}

bool IsDomainInactive(const dscc::DomainInfo& info) {
  return info.domain_status == kDomainStatusClosed || IsDomainCreateFailed(info);
}

QString DomainStatusText(const dscc::DomainInfo& info) {
  if (IsDomainCreateFailed(info)) {
    return QStringLiteral("创建失败");
  }
  return info.domain_status == kDomainStatusClosed ? QStringLiteral("已关闭")
                                                   : QStringLiteral("运行中");
}

bool IsInstanceCreateFailed(const dscc::InstanceInfo& info) {
  return info.sync_status == kDomainSyncStatusFailed &&
         info.instance_code.startsWith(QStringLiteral("TMP_I"));
}

QString InstanceStatusText(const dscc::InstanceInfo& info) {
  // 同步失败的实例后端从来没收到过，它的 instance_status 还停在建库时写死的 0，
  // 按状态码渲染就成了"待审核"——一条谁也审不了的申请。失败判定必须先于状态码。
  if (IsInstanceCreateFailed(info)) {
    return QStringLiteral("创建失败");
  }
  switch (info.instance_status) {
    case kInstanceStatusPending:
      return QStringLiteral("待审核");
    case kInstanceStatusApproved:
      return QStringLiteral("已授权");
    case kInstanceStatusRejected:
      return QStringLiteral("已拒绝");
    case kInstanceStatusRunning:
      return QStringLiteral("运行中");
    case kInstanceStatusEnded:
      return QStringLiteral("已结束");
    case kInstanceStatusPaused:
      return QStringLiteral("已暂停");
    case kInstanceStatusExpired:
      return QStringLiteral("已过期");
    default:
      return QString::number(info.instance_status);
  }
}

QString AuditStatusText(uint32_t status) {
  switch (status) {
    case 0:
      return QStringLiteral("待审核");
    case 1:
      return QStringLiteral("已授权");
    case 2:
      return QStringLiteral("已拒绝");
    case 3:
      return QStringLiteral("已过期");
    default:
      return QString::number(status);
  }
}

QString PayerText(int pay_type) {
  switch (pay_type) {
    case 0:
      return QStringLiteral("无需支付");
    case 2:
      return QStringLiteral("使用方");
    default:
      return QStringLiteral("创建方");
  }
}

DsccBridge::DsccBridge() { RegisterDsccMetaTypes(); }

DsccBridge::~DsccBridge() { Shutdown(); }

// 环境敏感地址/路径一律实时解析、不缓存。Ready() 额外校验 assets_ 初始化时的环境
// 是否仍是当前 config.ini 选定的环境；不一致则视为未就绪，迫使按新环境重建会话。
bool DsccBridge::Ready() const {
  return assets_ != nullptr && loaded_env_ == cli_config::CurrentEnvId();
}

void DsccBridge::SetDataChangeCallback(DataChangeFn cb) { data_change_cb_ = std::move(cb); }

bool DsccBridge::InitializeApp(QString* error) {
  if (!app_paths::EnsureDataRoot(error)) {
    return false;
  }

  // SSO、OpenBao KMS 与 Soketi 推送端点必须在任何 DSCC 网络操作之前注入。
  const cli_config::ServerProfile& profile = cli_config::CurrentProfile();
  dscc::SetServiceEndpoints(QLatin1String(profile.sso_url), QLatin1String(profile.openbao_url));
  dscc::SetSoketiEndpoint(QLatin1String(profile.soketi_ws_url),
                          QLatin1String(profile.soketi_app_key));
  dscc::SetLogFilePath(app_paths::CoreLogPath());

  // 把 CoreLib 诊断镜像进 Sentry。没有这一步，核心失败就只存在于上面那个日志
  // 文件里：一部分 CoreLib 错误（WCDB 在非 Qt 工作线程上抛的错、schema 迁移
  // 失败）根本不会变成 Notification，gRPC 那侧因此完全看不见。
  telemetry::InstallDsccLogSink();

  dscc::AppAssets app_assets(app_paths::MetaDbPath());
  app_assets.AddTrustedServer(QLatin1String(profile.api_base_url), QStringLiteral("{}"));
  return true;
}

namespace {

// 初始化失败是否属于登录凭证被拒（token 过期/无效）。域库凭证解析走
// OpenBao JWT 登录（/v1/auth/jwt/login），过期 token 返回 HTTP 400；
// 401/403 一并按认证失败处理。
bool IsAuthCredentialError(const dscc::Notification& notification) {
  switch (notification.code) {
    case dscc::Notification::kOpenBaoJwtRequired:
    case dscc::Notification::kOpenBaoJwtInvalid:
      return true;
    case dscc::Notification::kOpenBaoHttpError:
    case dscc::Notification::kOpenBaoHttpErrorWithReason: {
      const int status = notification.params.value(QStringLiteral("status_code")).toInt();
      return status == 400 || status == 401 || status == 403;
    }
    default:
      return false;
  }
}

}  // namespace

bool DsccBridge::StartUserSession(const Session& session, QString* error, bool* auth_failed) {
  if (auth_failed) {
    *auth_failed = false;
  }
  if (!session.IsValid()) {
    if (error) {
      *error = QStringLiteral("登录会话无效，请重新登录");
    }
    return false;
  }
  if (assets_) {
    Shutdown();
  }

  // 让守护进程侧的事件挂到同一个用户身上。没有这一步，dvagentd 的 Issue 只会
  // 带 sentry-native 自动生成的安装 UUID，与 dv 侧同一次故障对不上号。
  telemetry::SetUser(session.user_id, session.user_name);

  const QString domain_db_path = app_paths::UserDomainDbPath(session.user_id);
  QDir().mkpath(QFileInfo(domain_db_path).absolutePath());
  const bool domain_db_existed = QFileInfo::exists(domain_db_path);

  const QString server_url = QLatin1String(cli_config::CurrentProfile().api_base_url);
  assets_ = std::make_unique<dscc::UserAssets>(domain_db_path, QString());
  assets_->SetMetaDbPath(app_paths::MetaDbPath());
  assets_->SetCurrentUser(session.user_id, session.user_name, server_url, session.access_token,
                          session.refresh_token);

  // Initialize 过程中的 ErrorOccurred 即初始化失败（域库凭证解析、建库等）。
  dscc::Notification init_error;
  const QMetaObject::Connection conn = QObject::connect(
      static_cast<dscc::ActiveNotify*>(assets_.get()), &dscc::ActiveNotify::ErrorOccurred,
      [&init_error](dscc::Notification notification) {
        if (init_error.IsEmpty()) {
          init_error = notification;
        }
      });
  assets_->Initialize();
  QObject::disconnect(conn);

  if (init_error.IsEmpty() && !domain_db_existed && !QFileInfo::exists(domain_db_path)) {
    init_error =
        dscc::Notification(dscc::Notification::kDbNotInitialized, dscc::Notification::kError);
  }

  if (!init_error.IsEmpty()) {
    assets_->Shutdown();
    assets_.reset();
    if (auth_failed) {
      *auth_failed = IsAuthCredentialError(init_error);
    }
    if (error) {
      *error = NotificationText(init_error, QStringLiteral("初始化用户数据失败"));
    }
    return false;
  }
  // 监听 CoreLib 实时推送与后台增量更新，供守护进程即时广播给 WebUI 订阅流。
  QObject::connect(assets_.get(), &dscc::UserAssets::PushMessageReceived, assets_.get(),
                   [this](const dscc::MessageInfo& msg, const QString& event_type) {
                     if (!data_change_cb_) {
                       return;
                     }
                     DataChangeNotification notice;
                     notice.kind = QStringLiteral("message");
                     notice.event_type = event_type;
                     notice.message_code = msg.message_code;
                     notice.message = msg.content;
                     data_change_cb_(notice);
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::BackgroundDataUpdated, assets_.get(),
                   [this]() {
                     if (!data_change_cb_) {
                       return;
                     }
                     DataChangeNotification notice;
                     notice.kind = QStringLiteral("data_updated");
                     data_change_cb_(notice);
                   });

  // 记录本次会话初始化所用环境，供 Ready() 检测后续的 `dv config use` 切换。
  loaded_env_ = cli_config::CurrentEnvId();
  return true;
}

void DsccBridge::Shutdown() {
  // 先摘 sink 再关 CoreLib：下面的 UserAssets::Shutdown() 自己还会打日志，
  // 而此时 telemetry 可能已经在关停路径上了。
  telemetry::RemoveDsccLogSink();
  if (assets_) {
    assets_->Shutdown();
    assets_.reset();
  }
  loaded_env_.clear();
}

bool DsccBridge::SyncData(int timeout_ms) {
  if (!assets_) {
    return false;
  }

  OpWaiter waiter(timeout_ms);
  QObject::connect(assets_.get(), &dscc::UserAssets::DataSyncFinished, waiter.Context(),
                   [&waiter](uint32_t operation_id) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  const dscc::Handle handle = assets_->SyncData();
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec().ok;
}

QList<dscc::DomainInfo> DsccBridge::ListDomains() const {
  return assets_ ? assets_->ListDomains() : QList<dscc::DomainInfo>();
}

std::optional<dscc::DomainInfo> DsccBridge::DetailDomain(const QString& domain_code) const {
  if (!assets_ || domain_code.trimmed().isEmpty()) {
    return std::nullopt;
  }
  return assets_->DetailDomainInfo(domain_code.trimmed());
}

std::optional<dscc::DomainInfo> DsccBridge::FindDomainByIdentifier(
    const QString& identifier) const {
  const QString trimmed = identifier.trimmed();
  if (!assets_ || trimmed.isEmpty()) {
    return std::nullopt;
  }

  // 仅按安全域编号解析：名称可能重复、公钥不便输入，均不再作为查找依据。
  return assets_->DetailDomainInfo(trimmed);
}

QList<dscc::InstanceInfo> DsccBridge::ListInstances(const QString& domain_code) const {
  return assets_ ? assets_->ListInstances(domain_code.trimmed()) : QList<dscc::InstanceInfo>();
}

std::optional<dscc::InstanceInfo> DsccBridge::DetailInstance(const QString& instance_code) const {
  if (!assets_ || instance_code.trimmed().isEmpty()) {
    return std::nullopt;
  }
  return assets_->DetailInstance(instance_code.trimmed());
}

QList<dscc::AuditInfo> DsccBridge::ListAudits(const QString& domain_code,
                                              uint32_t apply_type) const {
  return assets_ ? assets_->ListAudits(domain_code.trimmed(), apply_type)
                 : QList<dscc::AuditInfo>();
}

QList<dscc::MessageInfo> DsccBridge::ListMessages() const {
  return assets_ ? assets_->ListMessages() : QList<dscc::MessageInfo>();
}

std::optional<dscc::VisibleUserInfo> DsccBridge::DetailVisibleUser(
    const QString& auth_user_id) const {
  if (!assets_ || auth_user_id.trimmed().isEmpty()) {
    return std::nullopt;
  }
  return assets_->DetailVisibleUserInfo(auth_user_id.trimmed());
}

bool DsccBridge::AddEncryptRecord(const dscc::EncryptRecordInfo& record) {
  return assets_ != nullptr && assets_->AddEncryptRecord(record);
}

QList<dscc::EncryptRecordInfo> DsccBridge::ListEncryptRecords(const QString& domain_code,
                                                              int limit) const {
  return assets_ ? assets_->ListEncryptRecords(domain_code, limit)
                 : QList<dscc::EncryptRecordInfo>();
}

bool DsccBridge::UpsertTransferRecord(const dscc::TransferRecordInfo& record) {
  return assets_ != nullptr && assets_->UpsertTransferRecord(record);
}

QList<dscc::TransferRecordInfo> DsccBridge::ListTransferRecords(int limit) const {
  return assets_ ? assets_->ListTransferRecords(limit) : QList<dscc::TransferRecordInfo>();
}

bool DsccBridge::DeleteTransferRecord(qint64 id) {
  return assets_ != nullptr && assets_->DeleteTransferRecord(id);
}

QStringList DsccBridge::ListDbTables() {
  QStringList tables;
  if (!assets_) {
    return tables;
  }
  // 复用 CoreLib 已解密并保持打开的域库句柄（经门面新增的 GetDomainDb 暴露）。
  dscc::db::DomainDb* domain_db = assets_->GetDomainDb();
  WCDB::Database* db = domain_db != nullptr ? domain_db->Database() : nullptr;
  if (db == nullptr) {
    return tables;
  }

  WCDB::Handle handle = db->getHandle();
  WCDB::StatementSelect statement;
  statement.select({WCDB::Column("name")})
      .from(WCDB::TableOrSubquery::master())
      .where((WCDB::Column("type") == WCDB::BindParameter(1)) &&
             WCDB::Column("name").notLike(WCDB::BindParameter(2)))
      .order(WCDB::Column("name").asAscOrder());
  if (handle.prepare(statement)) {
    handle.bindText("table", 1);
    handle.bindText("sqlite_%", 2);
    while (handle.step() && !handle.done()) {
      tables.append(QString::fromStdString(std::string(handle.getText(0))));
    }
    handle.finalize();
  }
  handle.invalidate();
  return tables;
}

bool DsccBridge::ShowDbTable(const QString& table, QStringList* columns, QList<QStringList>* rows) {
  if (columns == nullptr || rows == nullptr) {
    return false;
  }
  columns->clear();
  rows->clear();

  const std::string table_std = table.trimmed().toStdString();
  if (!assets_ || !IsSafeIdentifier(table_std)) {
    return false;
  }
  dscc::db::DomainDb* domain_db = assets_->GetDomainDb();
  WCDB::Database* db = domain_db != nullptr ? domain_db->Database() : nullptr;
  if (db == nullptr) {
    return false;
  }

  WCDB::Handle handle = db->getHandle();
  WCDB::StatementSelect statement;
  statement.select({WCDB::Column::all()}).from(table_std);
  // prepare 失败即表不存在/无法读取。
  if (!handle.prepare(statement)) {
    handle.invalidate();
    return false;
  }

  const int column_count = handle.getNumberOfColumns();
  for (int i = 0; i < column_count; ++i) {
    columns->append(QString::fromStdString(std::string(handle.getColumnName(i))));
  }
  while (handle.step() && !handle.done()) {
    QStringList row;
    row.reserve(column_count);
    for (int i = 0; i < column_count; ++i) {
      row.append(ColumnValueAsString(handle, i));
    }
    rows->append(std::move(row));
  }
  handle.finalize();
  handle.invalidate();
  return true;
}

OpResult DsccBridge::CreateDomain(const dscc::DomainInfo& info, QString* domain_code_out) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::DomainCreated, waiter.Context(),
                   [&waiter, domain_code_out](uint32_t operation_id, QString domain_code) {
                     if (!waiter.Matches(operation_id)) {
                       return;
                     }
                     if (domain_code_out) {
                       *domain_code_out = domain_code;
                     }
                     waiter.Finish(true);
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::DomainCreateFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("创建安全域失败")));
                     }
                   });
  const dscc::Handle handle = assets_->CreateDomain(info);
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::UpdateDomainDesc(const QString& domain_code, const QString& desc) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::DomainUpdated, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::DomainUpdateFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(false, NotificationText(notification,
                                                             QStringLiteral("更新安全域描述失败")));
                     }
                   });
  const dscc::Handle handle = assets_->UpdateDomainDesc(domain_code.trimmed(), desc.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::CloseDomain(const QString& domain_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::CloseDomainSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::CloseDomainFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("关闭安全域失败")));
                     }
                   });
  const dscc::Handle handle = assets_->CloseDomain(domain_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::DeleteDomain(const QString& domain_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::DeleteDomainSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::DeleteDomainFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("删除安全域失败")));
                     }
                   });
  const dscc::Handle handle = assets_->DeleteDomain(domain_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::ArchiveDomain(const QString& domain_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::ArchiveDomainSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::ArchiveDomainFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("归档安全域失败")));
                     }
                   });
  const dscc::Handle handle = assets_->ArchiveDomain(domain_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::UnarchiveDomain(const QString& domain_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::UnarchiveDomainSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::UnarchiveDomainFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("恢复安全域失败")));
                     }
                   });
  const dscc::Handle handle = assets_->UnarchiveDomain(domain_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::AddUserToDomain(const QString& domain_code, const QString& user_id) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::AddUserToDomainSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::AddUserToDomainFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false, NotificationText(notification, QStringLiteral("添加可见用户失败")));
        }
      });
  const dscc::Handle handle = assets_->AddUserToDomain(domain_code.trimmed(), user_id.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::RemoveUserFromDomain(const QString& domain_code, const QString& user_id) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::RemoveUserFromDomainSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::RemoveUserFromDomainFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false, NotificationText(notification, QStringLiteral("移除可见用户失败")));
        }
      });
  const dscc::Handle handle =
      assets_->RemoveUserFromDomain(domain_code.trimmed(), user_id.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::AuditRequest(const QString& audit_code, const QString& file_code,
                                  bool approved, const QString& reason) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::AuditRequestSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::AuditRequestFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false, NotificationText(notification, QStringLiteral("提交审核失败")));
        }
      });
  const dscc::Handle handle =
      assets_->AuditRequest(audit_code.trimmed(), file_code.trimmed(), approved, reason.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::AuditInstanceRequest(const QString& instance_code, bool approved) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::AuditInstanceRequestSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::AuditInstanceRequestFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(false, NotificationText(notification,
                                                             QStringLiteral("审核实例化申请失败")));
                     }
                   });
  const dscc::Handle handle = assets_->AuditInstanceRequest(instance_code.trimmed(), approved);
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::ReadMessage(const QString& message_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::MessageRead, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::MessageReadFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false, NotificationText(notification, QStringLiteral("标记消息已读失败")));
        }
      });
  const dscc::Handle handle = assets_->ReadMessage(message_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::ReadAllMessages() {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::AllMessagesRead, waiter.Context(),
                   [&waiter](uint32_t operation_id) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::AllMessagesReadFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false,
                           NotificationText(notification, QStringLiteral("标记全部消息已读失败")));
                     }
                   });
  const dscc::Handle handle = assets_->ReadAllMessages();
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::DeleteMessage(const QString& message_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::MessageDeleted, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::MessageDeleteFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("删除消息失败")));
                     }
                   });
  const dscc::Handle handle = assets_->DeleteMessage(message_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::EncryptFile(const QString& src_file, const QString& dst_file,
                                 const QString& public_key, const ProgressFn& progress) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(
      assets_.get(), &dscc::UserAssets::CryptoOperationProgress, waiter.Context(),
      [&waiter, &progress](uint32_t operation_id, uint64_t processed_bytes, uint64_t total_bytes) {
        if (!waiter.Matches(operation_id)) {
          return;
        }
        waiter.Touch();
        if (progress) {
          progress(quint64(processed_bytes), quint64(total_bytes));
        }
      });
  QObject::connect(assets_.get(), &dscc::UserAssets::CryptoOperationFinish, waiter.Context(),
                   [&waiter, dst_file](uint32_t operation_id) {
                     if (!waiter.Matches(operation_id)) {
                       return;
                     }
                     // 与桌面端一致：Finish 后以目标文件落盘为准判定成功。
                     if (QFileInfo(dst_file).isFile()) {
                       waiter.Finish(true);
                     } else {
                       waiter.Finish(false, QStringLiteral("加密完成但未生成目标文件"));
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::CryptoOperationCanceled, waiter.Context(),
                   [&waiter](uint32_t operation_id) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(false, QStringLiteral("加密操作已取消"));
                     }
                   });
  const dscc::Handle handle =
      assets_->EncryptFile(src_file.trimmed(), dst_file.trimmed(), public_key.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                                    qint64 expire_date_ms, QString* instance_code_out) {
  return CreateInstance(info, whitelist_path, expire_date_ms, dscc::ArgvWhitelistSpec(),
                        instance_code_out);
}

OpResult DsccBridge::CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                                    qint64 expire_date_ms, const dscc::ArgvWhitelistSpec& argv_spec,
                                    QString* instance_code_out) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::InstanceCreated, waiter.Context(),
                   [&waiter, instance_code_out](uint32_t operation_id, QString instance_code) {
                     if (!waiter.Matches(operation_id)) {
                       return;
                     }
                     if (instance_code_out) {
                       *instance_code_out = instance_code;
                     }
                     waiter.Finish(true);
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::InstanceCreateFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("创建实例失败")));
                     }
                   });
  const dscc::Handle handle =
      assets_->CreateInstance(info, whitelist_path.trimmed(), expire_date_ms, argv_spec);
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::StartInstance(const QString& instance_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::InstanceStarted, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::InstanceStartFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("启动实例失败")));
                     }
                   });
  const dscc::Handle handle = assets_->StartInstance(instance_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::RecoverInstance(const QString& instance_code, int* domain_id_out) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::InstanceRecovered, waiter.Context(),
                   [&waiter, domain_id_out](uint32_t operation_id, QString, int trammel_domain_id) {
                     if (!waiter.Matches(operation_id)) {
                       return;
                     }
                     if (domain_id_out) {
                       *domain_id_out = trammel_domain_id;
                     }
                     waiter.Finish(true);
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::InstanceRecoverFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false, NotificationText(notification, QStringLiteral("恢复实例挂载失败")));
        }
      });
  const dscc::Handle handle = assets_->RecoverInstance(instance_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::DeleteInstance(const QString& instance_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::InstanceDeleted, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::InstanceDeleteFailed, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, dscc::Notification notification) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(
                           false, NotificationText(notification, QStringLiteral("删除实例失败")));
                     }
                   });
  const dscc::Handle handle = assets_->DeleteInstance(instance_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::AddWhitelistToInstance(const QString& instance_code, const QString& file_path,
                                            qint64 expire_date_ms) {
  return AddWhitelistToInstance(instance_code, file_path, expire_date_ms,
                                dscc::ArgvWhitelistSpec());
}

OpResult DsccBridge::AddWhitelistToInstance(const QString& instance_code, const QString& file_path,
                                            qint64 expire_date_ms,
                                            const dscc::ArgvWhitelistSpec& argv_spec,
                                            const QString& apply_reason) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::AddWhitelistToInstanceSuccess,
                   waiter.Context(), [&waiter](uint32_t operation_id, QString, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::AddWhitelistToInstanceFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false,
                        NotificationText(notification, QStringLiteral("添加应用白名单失败")));
        }
      });
  const dscc::Handle handle =
      assets_->AddWhitelistToInstance(instance_code.trimmed(), file_path.trimmed(), expire_date_ms,
                                      argv_spec, apply_reason.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::RemoveWhitelistFromInstance(const QString& instance_code,
                                                 const QString& file_code) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::RemoveWhitelistFromInstanceSuccess,
                   waiter.Context(), [&waiter](uint32_t operation_id, QString, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::RemoveWhitelistFromInstanceFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false,
                        NotificationText(notification, QStringLiteral("移除应用白名单失败")));
        }
      });
  const dscc::Handle handle =
      assets_->RemoveWhitelistFromInstance(instance_code.trimmed(), file_code.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::ExportFileFromInstance(const QString& instance_code, const QString& file_path,
                                            const QString& apply_reason) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::ExportFileFromInstanceSuccess,
                   waiter.Context(), [&waiter](uint32_t operation_id, QString, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::ExportFileFromInstanceFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false, NotificationText(notification, QStringLiteral("提交导出申请失败")));
        }
      });
  const dscc::Handle handle = assets_->ExportFileFromInstance(
      instance_code.trimmed(), file_path.trimmed(), apply_reason.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

OpResult DsccBridge::ImportFileToInstance(const QString& instance_code, const QString& file_path,
                                          const ProgressFn& progress) {
  if (!assets_) {
    return NotReady();
  }

  OpWaiter waiter(kOpTimeoutMs);
  QObject::connect(assets_.get(), &dscc::UserAssets::ImportFileToInstanceProgress, waiter.Context(),
                   [&waiter, &progress](uint32_t operation_id, QString, QString,
                                        uint64_t processed_bytes, uint64_t total_bytes) {
                     if (!waiter.Matches(operation_id)) {
                       return;
                     }
                     waiter.Touch();
                     if (progress) {
                       progress(quint64(processed_bytes), quint64(total_bytes));
                     }
                   });
  QObject::connect(assets_.get(), &dscc::UserAssets::ImportFileToInstanceSuccess, waiter.Context(),
                   [&waiter](uint32_t operation_id, QString, QString) {
                     if (waiter.Matches(operation_id)) {
                       waiter.Finish(true);
                     }
                   });
  QObject::connect(
      assets_.get(), &dscc::UserAssets::ImportFileToInstanceFailed, waiter.Context(),
      [&waiter](uint32_t operation_id, QString, QString, dscc::Notification notification) {
        if (waiter.Matches(operation_id)) {
          waiter.Finish(false, NotificationText(notification, QStringLiteral("导入文件失败")));
        }
      });
  const dscc::Handle handle =
      assets_->ImportFileToInstance(instance_code.trimmed(), file_path.trimmed());
  waiter.SetOperationId(handle.GetOperationId());
  handle.Submit();
  return waiter.Exec();
}

}  // namespace bridge
