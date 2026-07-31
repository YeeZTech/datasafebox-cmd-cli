#include "daemon/dvagent_service.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QList>
#include <QStringList>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "bridge/jwt_claims.h"
#include "bridge/session_store.h"
#include "config/cli_config.h"
#include "daemon/fs_browser.h"
#include "daemon/proto_convert.h"
#include "daemon/record_store.h"
#include "daemon/transfer_manager.h"

namespace daemon_rt {
namespace {

using daemon_convert::Fill;
using dvagent::v1::StatusReply;

// 加密输出路径的推导：默认 <源文件名>.sealed 落在输出目录（缺省为源文件所在目录），
// 重名时追加 " (N)"。与 `dv domain encrypt` 的 ResolveTargetFilePath 同一套规则——
// 两个入口对同一次加密必须给出同一个文件名。
//
// 之所以在守护进程侧做：重名判定要 stat 目标目录，而 Web 端的调用方（浏览器、
// dvwebd）都看不到这台机器的文件系统，只能把这件事交给真正会写文件的进程。
// `output` 可以是目录、完整目标文件路径，或空串。
QString ResolveEncryptTargetPath(const QString& source_file, const QString& output) {
  const QFileInfo source_info(source_file.trimmed());
  const QString source_name = source_info.fileName().trimmed();
  if (source_name.isEmpty()) {
    return QString();
  }

  const QString trimmed_output = output.trimmed();
  if (!trimmed_output.isEmpty() && !QFileInfo(trimmed_output).isDir()) {
    return QDir::cleanPath(trimmed_output);
  }

  const QString target_dir_path =
      trimmed_output.isEmpty() ? source_info.absolutePath() : trimmed_output;
  QDir target_dir(target_dir_path);
  QString candidate = QDir::cleanPath(target_dir.filePath(source_name + QStringLiteral(".sealed")));
  if (!QFileInfo::exists(candidate)) {
    return candidate;
  }
  for (int i = 1; i < 10000; ++i) {
    candidate =
        QDir::cleanPath(target_dir.filePath(source_name + QStringLiteral(" (%1).sealed").arg(i)));
    if (!QFileInfo::exists(candidate)) {
      return candidate;
    }
  }
  return QString();
}

void SetOk(StatusReply* s) {
  s->set_code(0);
  s->clear_message();
}

void SetFromOp(StatusReply* s, const bridge::OpResult& r) {
  if (r.ok) {
    SetOk(s);
  } else {
    s->set_code(1);
    s->set_message(r.error.toStdString());
  }
}

constexpr const char* kSessionExpiredMessage = "登录已过期，请使用 'dv auth login' 重新登录。";

// 删除实例成功后，SDK 已卸载加密分区，但挂载点目录 /mnt/<实例编号> 仍残留。
// 尽力清理：rmdir 仅删除空目录，若仍挂载或非空则原样保留，绝不误删数据。
void RemoveMountPointDir(const std::string& instance_code) {
  if (instance_code.empty()) {
    return;
  }
  QDir().rmdir(QStringLiteral("/mnt/%1").arg(QString::fromStdString(instance_code)));
}

}  // namespace

DvAgentServiceImpl::DvAgentServiceImpl(BridgeExecutor& executor, bridge::DsccBridge& bridge,
                                       bridge::BackendClient& backend, EventDispatcher& dispatcher,
                                       InstanceMonitor& monitor)
    : executor_(executor),
      bridge_(bridge),
      backend_(backend),
      dispatcher_(dispatcher),
      monitor_(monitor) {}

// All EnsureSession/bridge access below runs inside executor_.Run, i.e. on the
// dedicated bridge thread, so touching UserAssets/WCDB is thread-safe.
bool DvAgentServiceImpl::EnsureSession(StatusReply* reply) {
  const auto session = bridge::session_store::Load();
  if (!session.has_value() || !session->IsValid()) {
    reply->set_code(3);
    reply->set_message("未登录");
    return false;
  }
  // token 过期在 Ready() 短路之前本地判定（读 exp claim，无网络请求），
  // 使会话中途过期也能被每条命令感知，而不是继续静默用本地缓存。
  if (bridge::IsJwtExpired(session->access_token)) {
    reply->set_code(3);
    reply->set_message(kSessionExpiredMessage);
    return false;
  }
  if (bridge_.Ready()) {
    ReconcileRunningInstances();
    return true;
  }
  QString error;
  bool auth_failed = false;
  if (!bridge_.InitializeApp(&error) || !bridge_.StartUserSession(*session, &error, &auth_failed)) {
    if (auth_failed) {
      reply->set_code(3);
      reply->set_message(QStringLiteral("%1（%2）")
                             .arg(QString::fromUtf8(kSessionExpiredMessage), error)
                             .toStdString());
    } else {
      reply->set_code(1);
      reply->set_message(error.toStdString());
    }
    return false;
  }
  // 惰性重建了会话（守护进程重启后首个命令、或 config use 切环境）：先尽力
  // 同步一轮再做实例状态校准，避免按过期的本地状态恢复已在别处删除的实例。
  bridge_.SyncData();
  reconciled_ = false;
  ReconcileRunningInstances();
  return true;
}

void DvAgentServiceImpl::ReconcileRunningInstances() {
  if (reconciled_ || !bridge_.Ready()) {
    return;
  }
  // 单趟完成即置位：失败的实例只记日志，不在后续每条命令上反复重试
  // （用户可用 dv instance start 手动恢复，或重新登录触发新一趟）。
  reconciled_ = true;
  const auto session = bridge::session_store::Load();
  if (!session.has_value()) {
    return;
  }
  const QString user_id = session->user_id.trimmed();
  for (const auto& domain : bridge_.ListDomains()) {
    for (const auto& inst : bridge_.ListInstances(domain.domain_code)) {
      if (inst.instance_status != bridge::kInstanceStatusRunning ||
          inst.creator_user_id.trimmed() != user_id) {
        continue;
      }
      int domain_id = 0;
      const auto result = bridge_.RecoverInstance(inst.instance_code, &domain_id);
      if (!result.ok) {
        std::cerr << "dvagentd: 恢复实例 " << inst.instance_code.toStdString()
                  << " 挂载失败: " << result.error.toStdString() << std::endl;
        continue;
      }
      if (domain_id > 0) {
        monitor_.Register(inst.instance_code.toStdString(), domain_id,
                          QStringLiteral("/mnt/%1").arg(inst.instance_code).toStdString());
      }
    }
  }
}

void DvAgentServiceImpl::RestoreSession() {
  std::lock_guard<std::mutex> lock(op_mutex_);
  executor_.RunVoid([this]() {
    const auto session = bridge::session_store::Load();
    if (!session.has_value() || !session->IsValid()) {
      return;
    }
    QString error;
    if (!bridge_.InitializeApp(&error) || !bridge_.StartUserSession(*session, &error)) {
      return;  // best-effort: handlers retry lazily via EnsureSession
    }
    bridge_.SyncData();
    // Design "恢复" step: after a machine reboot the LUKS mounts and kernel
    // domains of still-"running" instances are gone - remount/re-register
    // them (no-op when only the daemon restarted and the mounts survived)
    // and rebuild InstanceMonitor so kernel events keep being attributed.
    reconciled_ = false;
    ReconcileRunningInstances();
  });
}

// ---- session ----

grpc::Status DvAgentServiceImpl::Login(grpc::ServerContext*, const dvagent::v1::LoginRequest* req,
                                       dvagent::v1::LoginReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    bridge::Session session;
    session.user_id = QString::fromStdString(req->user_id());
    session.user_name = QString::fromStdString(req->user_name());
    session.display_name = QString::fromStdString(req->display_name());
    session.access_token = QString::fromStdString(req->access_token());
    session.refresh_token = QString::fromStdString(req->refresh_token());
    session.server_url = QString::fromStdString(req->server_url());
    session.login_time =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));

    if (!session.IsValid()) {
      reply->mutable_status()->set_code(2);
      reply->mutable_status()->set_message("登录信息不完整");
      return grpc::Status::OK;
    }

    // Start the session first; only persist session.json once the bridge is up
    // so a failed start never leaves a stale logged-in file behind.
    // StartUserSession is unconditional so an explicit login as a different
    // user is adopted even when a previous session is already active (the
    // bridge tears the old UserAssets down internally before starting the new).
    QString error;
    if (!bridge_.InitializeApp(&error) || !bridge_.StartUserSession(session, &error)) {
      reply->mutable_status()->set_code(1);
      reply->mutable_status()->set_message(error.toStdString());
      return grpc::Status::OK;
    }
    if (!bridge::session_store::Save(session, &error)) {
      reply->mutable_status()->set_code(1);
      reply->mutable_status()->set_message(error.toStdString());
      return grpc::Status::OK;
    }
    bridge_.SyncData();  // best-effort initial sync
    // 显式登录后重跑一趟实例状态校准：覆盖"开机时 token 已过期、RestoreSession
    // 未能恢复挂载，用户重新登录"的场景。
    reconciled_ = false;
    ReconcileRunningInstances();

    reply->mutable_user()->set_user_id(session.user_id.toStdString());
    reply->mutable_user()->set_user_name(session.user_name.toStdString());
    reply->mutable_user()->set_display_name(session.display_name.toStdString());
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::Logout(grpc::ServerContext*, const dvagent::v1::Empty*,
                                        dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    bridge_.Shutdown();
    bridge::session_store::Clear();
    SetOk(reply);
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::WhoAmI(grpc::ServerContext*, const dvagent::v1::Empty*,
                                        dvagent::v1::WhoAmIReply* reply) {
  // 环境要先于任何提前返回填好：dvwebd 靠它对齐环境，而网关首次启动时往往还
  // 没有登录会话，若只在已登录分支填充就永远拿不到。
  reply->set_env(cli_config::CurrentEnvId().toStdString());

  // session.json is the shared source of truth for "logged in"; reading it does
  // not require the bridge, so this stays off the bridge thread.
  const auto session = bridge::session_store::Load();
  if (!session.has_value() || !session->IsValid()) {
    reply->mutable_status()->set_code(3);
    reply->mutable_status()->set_message("未登录");
    return grpc::Status::OK;
  }
  reply->mutable_user()->set_user_id(session->user_id.toStdString());
  reply->mutable_user()->set_user_name(session->user_name.toStdString());
  reply->mutable_user()->set_display_name(session->display_name.toStdString());
  reply->set_login_time(session->login_time.toStdString());
  SetOk(reply->mutable_status());
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::EnsureSession(grpc::ServerContext*, const dvagent::v1::Empty*,
                                               dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (EnsureSession(reply)) {
      SetOk(reply);
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::CheckArrears(grpc::ServerContext*, const dvagent::v1::Empty*,
                                              dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    const auto session = bridge::session_store::Load();
    if (!session.has_value() || !session->IsValid()) {
      reply->set_code(3);
      reply->set_message("未登录");
      return grpc::Status::OK;
    }
    if (!backend_.Enabled()) {
      SetOk(reply);
      return grpc::Status::OK;
    }
    const auto arrears = backend_.CheckArrears(session->access_token);
    if (arrears.ok) {
      SetOk(reply);
    } else if (arrears.blocked) {
      reply->set_code(1);
      reply->set_message(arrears.message.isEmpty() ? "账号欠费停服，操作受限"
                                                   : arrears.message.toStdString());
    } else {
      reply->set_code(1);
      reply->set_message(arrears.error.isEmpty() ? "欠费检查失败" : arrears.error.toStdString());
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::GetVisibleUser(grpc::ServerContext*,
                                                const dvagent::v1::UserRef* req,
                                                dvagent::v1::VisibleUserReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    const auto user = bridge_.DetailVisibleUser(QString::fromStdString(req->auth_user_id()));
    if (!user.has_value()) {
      reply->mutable_status()->set_code(5);
      reply->mutable_status()->set_message("未找到用户");
      return grpc::Status::OK;
    }
    Fill(reply->mutable_user(), *user);
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

// ---- domain ----

grpc::Status DvAgentServiceImpl::ListDomains(grpc::ServerContext*,
                                             const dvagent::v1::ListDomainsRequest*,
                                             dvagent::v1::DomainListReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    // 读本地缓存即可：CoreDaemon 每 10s 周期同步维护新鲜度，读路径不再阻塞同步。
    for (const auto& d : bridge_.ListDomains()) {
      Fill(reply->add_domains(), d);
    }
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::GetDomain(grpc::ServerContext*, const dvagent::v1::DomainRef* req,
                                           dvagent::v1::DomainReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    // 读本地缓存即可：CoreDaemon 每 10s 周期同步维护新鲜度，读路径不再阻塞同步。
    const auto domain = bridge_.FindDomainByIdentifier(QString::fromStdString(req->identifier()));
    if (!domain.has_value()) {
      reply->mutable_status()->set_code(5);
      reply->mutable_status()->set_message("未找到安全域");
      return grpc::Status::OK;
    }
    Fill(reply->mutable_domain(), *domain);
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::CreateDomain(grpc::ServerContext*,
                                              const dvagent::v1::CreateDomainRequest* req,
                                              dvagent::v1::DomainReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    dscc::DomainInfo info;
    info.domain_name = QString::fromStdString(req->domain_name());
    info.remarks = QString::fromStdString(req->remarks());
    info.pay_type = req->pay_type();
    for (const auto& vu : req->visible_users()) {
      dscc::VisibleUserInfo u;
      u.account = QString::fromStdString(vu.account());
      u.auth_user_id = QString::fromStdString(vu.auth_user_id());
      u.auth_user_name = QString::fromStdString(vu.auth_user_name());
      u.display_name = QString::fromStdString(vu.display_name());
      info.visible_users.append(u);
    }
    QString domain_code;
    const auto result = bridge_.CreateDomain(info, &domain_code);
    SetFromOp(reply->mutable_status(), result);
    if (result.ok) {
      bridge_.SyncData();
      const auto created = bridge_.DetailDomain(domain_code);
      if (created.has_value()) {
        Fill(reply->mutable_domain(), *created);
      } else {
        reply->mutable_domain()->set_domain_code(domain_code.toStdString());
      }
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::UpdateDomain(grpc::ServerContext*,
                                              const dvagent::v1::UpdateDomainRequest* req,
                                              dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.UpdateDomainDesc(QString::fromStdString(req->domain_code()),
                                              QString::fromStdString(req->remarks())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::CloseDomain(grpc::ServerContext*,
                                             const dvagent::v1::DomainRef* req,
                                             dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.CloseDomain(QString::fromStdString(req->identifier())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::DeleteDomain(grpc::ServerContext*,
                                              const dvagent::v1::DomainRef* req,
                                              dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.DeleteDomain(QString::fromStdString(req->identifier())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::ArchiveDomain(grpc::ServerContext*,
                                               const dvagent::v1::DomainRef* req,
                                               dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.ArchiveDomain(QString::fromStdString(req->identifier())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::UnarchiveDomain(grpc::ServerContext*,
                                                 const dvagent::v1::DomainRef* req,
                                                 dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.UnarchiveDomain(QString::fromStdString(req->identifier())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::AddUserToDomain(grpc::ServerContext*,
                                                 const dvagent::v1::DomainUserRequest* req,
                                                 dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.AddUserToDomain(QString::fromStdString(req->domain_code()),
                                             QString::fromStdString(req->user_id())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::RemoveUserFromDomain(grpc::ServerContext*,
                                                      const dvagent::v1::DomainUserRequest* req,
                                                      dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.RemoveUserFromDomain(QString::fromStdString(req->domain_code()),
                                                  QString::fromStdString(req->user_id())));
    return grpc::Status::OK;
  });
}

// ---- instance ----

grpc::Status DvAgentServiceImpl::ListInstances(grpc::ServerContext*,
                                               const dvagent::v1::ListInstancesRequest* req,
                                               dvagent::v1::InstanceListReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    // 读本地缓存即可：CoreDaemon 每 10s 周期同步维护新鲜度，读路径不再阻塞同步。
    for (const auto& i : bridge_.ListInstances(QString::fromStdString(req->domain_code()))) {
      Fill(reply->add_instances(), i);
    }
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::GetInstance(grpc::ServerContext*,
                                             const dvagent::v1::InstanceRef* req,
                                             dvagent::v1::InstanceReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    const auto inst = bridge_.DetailInstance(QString::fromStdString(req->instance_code()));
    if (!inst.has_value()) {
      reply->mutable_status()->set_code(5);
      reply->mutable_status()->set_message("未找到实例");
      return grpc::Status::OK;
    }
    Fill(reply->mutable_instance(), *inst);
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::CreateInstance(grpc::ServerContext*,
                                                const dvagent::v1::CreateInstanceRequest* req,
                                                dvagent::v1::InstanceReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    dscc::InstanceInfo info = daemon_convert::ToInstanceInfo(req->info());
    QString instance_code;
    const auto result = bridge_.CreateInstance(info, QString::fromStdString(req->whitelist_path()),
                                               req->expire_date_ms(), &instance_code);
    SetFromOp(reply->mutable_status(), result);
    if (result.ok) {
      bridge_.SyncData();
      const auto created = bridge_.DetailInstance(instance_code);
      if (created.has_value()) {
        Fill(reply->mutable_instance(), *created);
      } else {
        reply->mutable_instance()->set_instance_code(instance_code.toStdString());
      }
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::StartInstance(grpc::ServerContext*,
                                               const dvagent::v1::InstanceRef* req,
                                               dvagent::v1::InstanceReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    const QString instance_code = QString::fromStdString(req->instance_code());

    // Already-"running" instance: the only thing start can still do is heal
    // the on-machine state (remount after a reboot). Idempotent: succeeds
    // without touching anything when the mount is intact, and never calls
    // /api/instance/run again.
    const auto existing = bridge_.DetailInstance(instance_code);
    if (existing.has_value() && existing->instance_status == bridge::kInstanceStatusRunning) {
      int domain_id = 0;
      const auto result = bridge_.RecoverInstance(instance_code, &domain_id);
      SetFromOp(reply->mutable_status(), result);
      if (result.ok) {
        if (domain_id > 0) {
          monitor_.Register(instance_code.toStdString(), domain_id,
                            QStringLiteral("/mnt/%1").arg(instance_code).toStdString());
        }
        const auto inst = bridge_.DetailInstance(instance_code);
        if (inst.has_value()) {
          Fill(reply->mutable_instance(), *inst);
        }
      }
      return grpc::Status::OK;
    }

    const auto result = bridge_.StartInstance(instance_code);
    SetFromOp(reply->mutable_status(), result);
    if (result.ok) {
      bridge_.SyncData();
      const auto inst = bridge_.DetailInstance(instance_code);
      if (inst.has_value()) {
        Fill(reply->mutable_instance(), *inst);
        // Register the running instance so kernel events (which carry the
        // kernel domain_id) can be attributed to it by InstanceMonitor.
        if (inst->domain_id > 0) {
          monitor_.Register(inst->instance_code.toStdString(), inst->domain_id,
                            QStringLiteral("/mnt/%1").arg(inst->instance_code).toStdString());
        }
      }
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::DeleteInstance(grpc::ServerContext*,
                                                const dvagent::v1::InstanceRef* req,
                                                dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    const auto result = bridge_.DeleteInstance(QString::fromStdString(req->instance_code()));
    SetFromOp(reply, result);
    if (result.ok) {
      monitor_.Unregister(req->instance_code());
      RemoveMountPointDir(req->instance_code());
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::AddWhitelist(grpc::ServerContext*,
                                              const dvagent::v1::WhitelistRequest* req,
                                              dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.AddWhitelistToInstance(QString::fromStdString(req->instance_code()),
                                                    QString::fromStdString(req->file_path()),
                                                    req->expire_date_ms()));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::RemoveWhitelist(grpc::ServerContext*,
                                                 const dvagent::v1::WhitelistRef* req,
                                                 dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply,
              bridge_.RemoveWhitelistFromInstance(QString::fromStdString(req->instance_code()),
                                                  QString::fromStdString(req->file_code())));
    return grpc::Status::OK;
  });
}

// ---- audit ----

grpc::Status DvAgentServiceImpl::ListAudits(grpc::ServerContext*,
                                            const dvagent::v1::ListAuditsRequest* req,
                                            dvagent::v1::AuditListReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    // 读本地缓存即可：CoreDaemon 每 10s 周期同步维护新鲜度，读路径不再阻塞同步。
    for (const auto& a :
         bridge_.ListAudits(QString::fromStdString(req->domain_code()), req->apply_type())) {
      Fill(reply->add_audits(), a);
    }
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::AuditRequest(grpc::ServerContext*,
                                              const dvagent::v1::AuditDecision* req,
                                              dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.AuditRequest(QString::fromStdString(req->audit_code()),
                                          QString::fromStdString(req->file_code()), req->approved(),
                                          QString::fromStdString(req->reason())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::AuditInstanceRequest(grpc::ServerContext*,
                                                      const dvagent::v1::AuditInstanceDecision* req,
                                                      dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.AuditInstanceRequest(QString::fromStdString(req->instance_code()),
                                                  req->approved()));
    return grpc::Status::OK;
  });
}

// ---- message ----

grpc::Status DvAgentServiceImpl::ListMessages(grpc::ServerContext*, const dvagent::v1::Empty*,
                                              dvagent::v1::MessageListReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    // 读本地缓存即可：CoreDaemon 每 10s 周期同步维护新鲜度，读路径不再阻塞同步。
    for (const auto& m : bridge_.ListMessages()) {
      Fill(reply->add_messages(), m);
    }
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::ReadMessage(grpc::ServerContext*,
                                             const dvagent::v1::MessageRef* req,
                                             dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.ReadMessage(QString::fromStdString(req->message_code())));
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::ReadAllMessages(grpc::ServerContext*, const dvagent::v1::Empty*,
                                                 dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.ReadAllMessages());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::DeleteMessage(grpc::ServerContext*,
                                               const dvagent::v1::MessageRef* req,
                                               dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    SetFromOp(reply, bridge_.DeleteMessage(QString::fromStdString(req->message_code())));
    return grpc::Status::OK;
  });
}

// ---- db (hidden maintenance: dump the encrypted local domain DB) ----

grpc::Status DvAgentServiceImpl::ListDbTables(grpc::ServerContext*, const dvagent::v1::Empty*,
                                              dvagent::v1::DbTableListReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    for (const QString& table : bridge_.ListDbTables()) {
      reply->add_tables(table.toStdString());
    }
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::ShowDbTable(grpc::ServerContext*,
                                             const dvagent::v1::DbTableRef* req,
                                             dvagent::v1::DbTableReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    QStringList columns;
    QList<QStringList> rows;
    if (!bridge_.ShowDbTable(QString::fromStdString(req->table()), &columns, &rows)) {
      reply->mutable_status()->set_code(5);  // not found / unreadable
      reply->mutable_status()->set_message("表不存在或无法读取: " + req->table());
      return grpc::Status::OK;
    }
    for (const QString& column : columns) {
      reply->add_columns(column.toStdString());
    }
    for (const QStringList& row : rows) {
      dvagent::v1::DbRow* out_row = reply->add_rows();
      for (const QString& value : row) {
        out_row->add_values(value.toStdString());
      }
    }
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

// ---- streaming file transfer ----

grpc::Status DvAgentServiceImpl::EncryptFile(grpc::ServerContext*,
                                             const dvagent::v1::EncryptFileRequest* req,
                                             grpc::ServerWriter<dvagent::v1::Progress>* writer) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    dvagent::v1::StatusReply gate;
    if (!EnsureSession(&gate)) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      *p.mutable_status() = gate;
      writer->Write(p);
      return grpc::Status::OK;
    }
    auto progress = [writer](quint64 done, quint64 total) {
      dvagent::v1::Progress p;
      p.set_processed_bytes(done);
      p.set_total_bytes(total);
      p.set_finished(false);
      writer->Write(p);
    };
    // dst_file 可留空（Web 端就不填）：重名判定要 stat 目标目录，只有本进程做得到。
    const QString target = ResolveEncryptTargetPath(QString::fromStdString(req->src_file()),
                                                    QString::fromStdString(req->dst_file()));
    if (target.isEmpty()) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      p.mutable_status()->set_code(2);
      p.mutable_status()->set_message("无法确定加密输出路径");
      writer->Write(p);
      return grpc::Status::OK;
    }
    const auto result = bridge_.EncryptFile(QString::fromStdString(req->src_file()), target,
                                            QString::fromStdString(req->public_key()), progress);

    // 落一条本地加密流水（成败都记）。这是"记录加密文件"功能的唯一写入点：
    // 加密由守护进程执行，只有它知道真实的源/目标路径与产物大小。
    EncryptRecord record;
    const auto session = bridge::session_store::Load();
    record.user_id = session.has_value() ? session->user_id : QString();
    record.domain_code = QString::fromStdString(req->domain_code());
    record.src_path = QString::fromStdString(req->src_file());
    record.dst_path = target;
    record.size = static_cast<uint64_t>(std::max<qint64>(0, QFileInfo(target).size()));
    record.created_at = QDateTime::currentSecsSinceEpoch();
    record.ok = result.ok;
    record.error = result.ok ? QString() : result.error;
    RecordStore::Instance().AddEncryptRecord(record);

    dvagent::v1::Progress fin;
    fin.set_finished(true);
    // 回传实际落盘路径：调用方（尤其是浏览器）无从推导重名后的 " (N).sealed"。
    fin.set_result_path(target.toStdString());
    SetFromOp(fin.mutable_status(), result);
    writer->Write(fin);
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::ImportFile(grpc::ServerContext*,
                                            const dvagent::v1::ImportRequest* req,
                                            grpc::ServerWriter<dvagent::v1::Progress>* writer) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    dvagent::v1::StatusReply gate;
    if (!EnsureSession(&gate)) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      *p.mutable_status() = gate;
      writer->Write(p);
      return grpc::Status::OK;
    }
    auto progress = [writer](quint64 done, quint64 total) {
      dvagent::v1::Progress p;
      p.set_processed_bytes(done);
      p.set_total_bytes(total);
      p.set_finished(false);
      writer->Write(p);
    };
    const auto result =
        bridge_.ImportFileToInstance(QString::fromStdString(req->instance_code()),
                                     QString::fromStdString(req->file_path()), progress);
    dvagent::v1::Progress fin;
    fin.set_finished(true);
    SetFromOp(fin.mutable_status(), result);
    writer->Write(fin);
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::ExportFile(grpc::ServerContext*,
                                            const dvagent::v1::ExportRequest* req,
                                            grpc::ServerWriter<dvagent::v1::Progress>* writer) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    dvagent::v1::StatusReply gate;
    if (!EnsureSession(&gate)) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      *p.mutable_status() = gate;
      writer->Write(p);
      return grpc::Status::OK;
    }
    // The bridge export op has no progress callback; emit a single final frame.
    const auto result = bridge_.ExportFileFromInstance(QString::fromStdString(req->instance_code()),
                                                       QString::fromStdString(req->file_path()));
    dvagent::v1::Progress fin;
    fin.set_finished(true);
    SetFromOp(fin.mutable_status(), result);
    writer->Write(fin);
    return grpc::Status::OK;
  });
}

// ---- realtime streams (no bridge access; run directly on the gRPC thread) ----

grpc::Status DvAgentServiceImpl::StreamEvents(grpc::ServerContext* ctx,
                                              const dvagent::v1::StreamEventsRequest* req,
                                              grpc::ServerWriter<dvagent::v1::Event>* writer) {
  auto sub = dispatcher_.AddSubscriber(req->domain_id());
  dvagent::v1::Event ev;
  while (!ctx->IsCancelled()) {
    if (sub->WaitPop(&ev, 500)) {
      if (!writer->Write(ev)) {
        break;  // client disconnected
      }
    }
  }
  dispatcher_.RemoveSubscriber(sub);
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::StreamInstanceStatus(
    grpc::ServerContext* ctx, const dvagent::v1::InstanceRef* req,
    grpc::ServerWriter<dvagent::v1::InstanceStatus>* writer) {
  const std::string code = req->instance_code();
  uint64_t last_ts = 0;
  int last_state = -1;
  bool first = true;
  while (!ctx->IsCancelled()) {
    const auto st = monitor_.Get(code);
    dvagent::v1::InstanceStatus out;
    out.set_instance_code(code);
    if (st.has_value()) {
      out.set_domain_id(st->domain_id);
      out.set_mount_point(st->mount_point);
      out.set_state(st->state == InstanceMonitor::State::kRunning
                        ? dvagent::v1::InstanceStatus::RUNNING
                        : dvagent::v1::InstanceStatus::STOPPED);
      out.set_last_event_ts(st->last_event_ts);
      if (first || st->last_event_ts != last_ts || static_cast<int>(st->state) != last_state) {
        if (!writer->Write(out)) {
          break;
        }
        last_ts = st->last_event_ts;
        last_state = static_cast<int>(st->state);
        first = false;
      }
    } else if (first) {
      out.set_state(dvagent::v1::InstanceStatus::STOPPED);
      if (!writer->Write(out)) {
        break;
      }
      first = false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
  return grpc::Status::OK;
}

// ---- 点对点文件传输：发送端（同样不走 bridge，直接在 gRPC 线程上跑）----

bool DvAgentServiceImpl::HasLiveSession(dvagent::v1::StatusReply* reply) {
  const auto session = bridge::session_store::Load();
  if (!session.has_value() || !session->IsValid()) {
    reply->set_code(3);
    reply->set_message("未登录");
    return false;
  }
  if (bridge::IsJwtExpired(session->access_token)) {
    reply->set_code(3);
    reply->set_message(kSessionExpiredMessage);
    return false;
  }
  return true;
}

// ---- 后台文件传输（发送端）----
//
// 传输归 TransferManager 所有，不绑定在任何一次 RPC 上：StartTransfer 立即返回，
// WatchTransfer 可反复挂载/断开。这几个处理器都不碰 CoreLib，故与实时流一样直接
// 在 gRPC 线程上跑，不进 executor_/op_mutex_——否则打开一个传输面板会排在一个可能
// 长达数分钟的加密作业后面。

grpc::Status DvAgentServiceImpl::StartTransfer(grpc::ServerContext*,
                                               const dvagent::v1::SendFileRequest* req,
                                               dvagent::v1::StartTransferReply* reply) {
  if (!HasLiveSession(reply->mutable_status())) {
    return grpc::Status::OK;
  }
  const auto session = bridge::session_store::Load();
  const QString user_id = session.has_value() ? session->user_id : QString();

  const QString signaling_url =
      QString::fromStdString(cli_config::CurrentProfile().transfer_signal_url);
  if (signaling_url.isEmpty()) {
    reply->mutable_status()->set_code(7);
    reply->mutable_status()->set_message("当前环境未配置文件传输信令服务");
    return grpc::Status::OK;
  }
  const QString file_path = QString::fromStdString(req->file_path()).trimmed();
  if (file_path.isEmpty() || !QFileInfo(file_path).isFile()) {
    reply->mutable_status()->set_code(5);
    reply->mutable_status()->set_message(
        QStringLiteral("待发送的文件不存在: %1").arg(file_path).toStdString());
    return grpc::Status::OK;
  }

  QString error;
  const std::string transfer_id = TransferManager::Instance().Start(
      file_path, QString::fromStdString(req->domain_code()), user_id, signaling_url,
      // 自签名信令服务只在 test 环境容忍，prod 必须校验证书。
      cli_config::CurrentEnvId() == QStringLiteral("test"), &error);
  if (transfer_id.empty()) {
    reply->mutable_status()->set_code(7);
    reply->mutable_status()->set_message(error.toStdString());
    return grpc::Status::OK;
  }
  reply->set_transfer_id(transfer_id);
  SetOk(reply->mutable_status());
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::WatchTransfer(
    grpc::ServerContext* ctx, const dvagent::v1::TransferRef* req,
    grpc::ServerWriter<dvagent::v1::TransferProgress>* writer) {
  dvagent::v1::StatusReply gate;
  if (!HasLiveSession(&gate)) {
    dvagent::v1::TransferProgress p;
    p.set_stage(dvagent::v1::TransferProgress::FINISHED);
    p.set_finished(true);
    *p.mutable_status() = gate;
    writer->Write(p);
    return grpc::Status::OK;
  }

  const bool found = TransferManager::Instance().Watch(
      req->transfer_id(), [writer, ctx](const TransferSnapshot& snapshot) {
        dvagent::v1::TransferProgress frame;
        // 每一帧都重复带上 stage 与 room_code：中途挂载的观察者靠下一帧就能拿回
        // 取件码，不需要回放缓冲。
        frame.set_stage(static_cast<dvagent::v1::TransferProgress::Stage>(snapshot.stage));
        frame.set_room_code(snapshot.room_code.toStdString());
        frame.set_file_name(snapshot.file_name.toStdString());
        frame.set_processed_bytes(snapshot.processed);
        frame.set_total_bytes(snapshot.total);
        if (snapshot.finished) {
          frame.set_finished(true);
          if (snapshot.ok) {
            frame.mutable_status()->set_code(0);
          } else {
            frame.mutable_status()->set_code(snapshot.canceled ? 7 : 1);
            frame.mutable_status()->set_message(snapshot.error.toStdString());
          }
        }
        // 写失败或客户端断开：停止观察即可，**绝不取消传输**——取件码有效期 1 小时，
        // 对方可能正要来取。中止只能走 CancelTransfer。
        return writer->Write(frame) && !ctx->IsCancelled();
      });

  if (!found) {
    dvagent::v1::TransferProgress p;
    p.set_stage(dvagent::v1::TransferProgress::FINISHED);
    p.set_finished(true);
    p.mutable_status()->set_code(5);
    p.mutable_status()->set_message("未找到传输任务: " + req->transfer_id());
    writer->Write(p);
  }
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::CancelTransfer(grpc::ServerContext*,
                                                const dvagent::v1::TransferRef* req,
                                                dvagent::v1::StatusReply* reply) {
  if (!HasLiveSession(reply)) {
    return grpc::Status::OK;
  }
  if (!TransferManager::Instance().Cancel(req->transfer_id())) {
    reply->set_code(5);
    reply->set_message("未找到传输任务: " + req->transfer_id());
    return grpc::Status::OK;
  }
  SetOk(reply);
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::ListActiveTransfers(grpc::ServerContext*,
                                                     const dvagent::v1::Empty*,
                                                     dvagent::v1::ActiveTransferListReply* reply) {
  if (!HasLiveSession(reply->mutable_status())) {
    return grpc::Status::OK;
  }
  for (const TransferSnapshot& snapshot : TransferManager::Instance().ListActive()) {
    dvagent::v1::ActiveTransfer* out = reply->add_transfers();
    out->set_transfer_id(snapshot.id);
    out->set_file_path(snapshot.file_path.toStdString());
    out->set_file_name(snapshot.file_name.toStdString());
    out->set_room_code(snapshot.room_code.toStdString());
    out->set_domain_code(snapshot.domain_code.toStdString());
    out->set_stage(static_cast<dvagent::v1::TransferProgress::Stage>(snapshot.stage));
    out->set_processed_bytes(snapshot.processed);
    out->set_total_bytes(snapshot.total);
    out->set_started_at(snapshot.started_at);
  }
  SetOk(reply->mutable_status());
  return grpc::Status::OK;
}

// ---- 本地操作记录 ----

grpc::Status DvAgentServiceImpl::ListEncryptRecords(
    grpc::ServerContext*, const dvagent::v1::ListEncryptRecordsRequest* req,
    dvagent::v1::EncryptRecordListReply* reply) {
  if (!HasLiveSession(reply->mutable_status())) {
    return grpc::Status::OK;
  }
  const auto session = bridge::session_store::Load();
  const QString user_id = session.has_value() ? session->user_id : QString();
  for (const EncryptRecord& record : RecordStore::Instance().ListEncryptRecords(
           user_id, QString::fromStdString(req->domain_code()), req->limit())) {
    dvagent::v1::EncryptRecordInfo* out = reply->add_records();
    out->set_id(record.id);
    out->set_domain_code(record.domain_code.toStdString());
    out->set_src_path(record.src_path.toStdString());
    out->set_dst_path(record.dst_path.toStdString());
    out->set_size(record.size);
    out->set_created_at(record.created_at);
    out->set_ok(record.ok);
    out->set_error(record.error.toStdString());
  }
  SetOk(reply->mutable_status());
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::ListTransferRecords(
    grpc::ServerContext*, const dvagent::v1::ListTransferRecordsRequest* req,
    dvagent::v1::TransferRecordListReply* reply) {
  if (!HasLiveSession(reply->mutable_status())) {
    return grpc::Status::OK;
  }
  const auto session = bridge::session_store::Load();
  const QString user_id = session.has_value() ? session->user_id : QString();
  for (const TransferRecord& record :
       RecordStore::Instance().ListTransferRecords(user_id, req->limit())) {
    dvagent::v1::TransferRecordInfo* out = reply->add_records();
    out->set_id(record.id);
    out->set_transfer_id(record.transfer_id.toStdString());
    out->set_direction(record.direction);
    out->set_file_path(record.file_path.toStdString());
    out->set_file_name(record.file_name.toStdString());
    out->set_size(record.size);
    out->set_bytes(record.bytes);
    out->set_room_code(record.room_code.toStdString());
    out->set_domain_code(record.domain_code.toStdString());
    out->set_instance_code(record.instance_code.toStdString());
    out->set_started_at(record.started_at);
    out->set_finished_at(record.finished_at);
    out->set_status(record.status);
    out->set_error(record.error.toStdString());
  }
  SetOk(reply->mutable_status());
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::DeleteTransferRecord(grpc::ServerContext*,
                                                      const dvagent::v1::TransferRecordRef* req,
                                                      dvagent::v1::StatusReply* reply) {
  if (!HasLiveSession(reply)) {
    return grpc::Status::OK;
  }
  const auto session = bridge::session_store::Load();
  const QString user_id = session.has_value() ? session->user_id : QString();
  if (!RecordStore::Instance().DeleteTransferRecord(user_id, req->id())) {
    reply->set_code(5);
    reply->set_message("未找到传输记录");
    return grpc::Status::OK;
  }
  SetOk(reply);
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::RecordTransfer(grpc::ServerContext*,
                                                const dvagent::v1::RecordTransferRequest* req,
                                                dvagent::v1::StatusReply* reply) {
  if (!HasLiveSession(reply)) {
    return grpc::Status::OK;
  }
  const auto session = bridge::session_store::Load();
  TransferRecord record;
  record.user_id = session.has_value() ? session->user_id : QString();
  // 接收端没有 transfer_id：取件全程在 dv 进程内完成，守护进程并未参与，只是事后
  // 收到这条回填。
  record.direction = kTransferDirectionRecv;
  record.file_path = QString::fromStdString(req->file_path());
  record.file_name = QString::fromStdString(req->file_name());
  record.size = req->size();
  record.bytes = req->ok() ? req->size() : 0;
  record.room_code = QString::fromStdString(req->room_code());
  record.instance_code = QString::fromStdString(req->instance_code());
  const int64_t now = QDateTime::currentSecsSinceEpoch();
  record.started_at = now;
  record.finished_at = now;
  record.status = req->ok() ? kTransferStatusOk : kTransferStatusFailed;
  record.error = QString::fromStdString(req->error());
  RecordStore::Instance().UpsertTransferRecord(record);
  SetOk(reply);
  return grpc::Status::OK;
}

// ---- 服务端文件浏览（不碰 CoreLib，直接在 gRPC 线程上跑）----

grpc::Status DvAgentServiceImpl::ListDirectory(grpc::ServerContext*,
                                               const dvagent::v1::ListDirectoryRequest* req,
                                               dvagent::v1::ListDirectoryReply* reply) {
  if (!HasLiveSession(reply->mutable_status())) {
    return grpc::Status::OK;
  }
  fs_browser::ListOptions options;
  options.show_hidden = req->show_hidden();
  options.dirs_only = req->dirs_only();
  options.name_filter = req->name_filter();

  fs_browser::DirListing listing;
  int code = 1;
  std::string error;
  if (!fs_browser::ListDirectory(req->path(), options, &listing, &code, &error)) {
    reply->mutable_status()->set_code(code);
    reply->mutable_status()->set_message(error);
    return grpc::Status::OK;
  }

  reply->set_path(listing.path);
  reply->set_parent(listing.parent);
  reply->set_truncated(listing.truncated);
  for (const fs_browser::DirEntry& entry : listing.entries) {
    dvagent::v1::DirEntry* out = reply->add_entries();
    out->set_name(entry.name);
    out->set_path(entry.path);
    out->set_is_dir(entry.is_dir);
    out->set_is_symlink(entry.is_symlink);
    out->set_size(entry.size);
    out->set_modified_at(entry.modified_at);
    out->set_readable(entry.readable);
  }
  reply->mutable_status()->set_code(0);
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::ListBlockDevices(grpc::ServerContext*, const dvagent::v1::Empty*,
                                                  dvagent::v1::BlockDeviceListReply* reply) {
  if (!HasLiveSession(reply->mutable_status())) {
    return grpc::Status::OK;
  }
  for (const fs_browser::BlockDevice& device : fs_browser::ListBlockDevices()) {
    dvagent::v1::BlockDevice* out = reply->add_devices();
    out->set_path(device.path);
    out->set_name(device.name);
    out->set_size_bytes(device.size_bytes);
    out->set_fs_type(device.fs_type);
    out->set_label(device.label);
    out->set_model(device.model);
    out->set_mount_point(device.mount_point);
    out->set_removable(device.removable);
    out->set_eligible(device.eligible);
    out->set_ineligible_reason(device.ineligible_reason);
  }
  reply->mutable_status()->set_code(0);
  return grpc::Status::OK;
}

}  // namespace daemon_rt
