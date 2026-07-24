#include "daemon/dvagent_service.h"

#include <QDateTime>
#include <QDir>
#include <QList>
#include <QStringList>
#include <chrono>
#include <iostream>
#include <thread>

#include "bridge/jwt_claims.h"
#include "bridge/session_store.h"
#include "config/cli_config.h"
#include "daemon/proto_convert.h"

namespace daemon_rt {
namespace {

using daemon_convert::Fill;
using dvagent::v1::StatusReply;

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
                                               req->whitelist_ttl_seconds(), &instance_code);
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
                                                    req->ttl_seconds()));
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
    const auto result = bridge_.EncryptFile(QString::fromStdString(req->src_file()),
                                            QString::fromStdString(req->dst_file()),
                                            QString::fromStdString(req->public_key()), progress);
    dvagent::v1::Progress fin;
    fin.set_finished(true);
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
                                                       QString::fromStdString(req->file_path()),
                                                       req->ttl_seconds());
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

}  // namespace daemon_rt
