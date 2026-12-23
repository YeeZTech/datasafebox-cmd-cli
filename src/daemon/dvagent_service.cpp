#include "daemon/dvagent_service.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QList>
#include <QStringList>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <sys/stat.h>

#include "bridge/argv_whitelist_input.h"
#include "bridge/jwt_claims.h"
#include "bridge/session_proto.h"
#include "bridge/session_store.h"
#include "config/cli_config.h"
#include "daemon/fs_browser.h"
#include "daemon/proto_convert.h"
#include "daemon/transfer_manager.h"
#include "dscc/core/crypto/sealed_path.h"
#include "dscc/core/kernel/trammel_client.h"
#include "dscc/core/storage/instance_paths.h"
#include "dscc/transfer/transfer_types.h"

namespace daemon_rt {
namespace {

using daemon_convert::Fill;
using dvagent::v1::StatusReply;

void SetOk(StatusReply* s) {
  s->set_code(0);
  s->clear_message();
}

QString NormalizePublicKeyHex(const QString& raw) {
  QString s = raw.trimmed();
  if (s.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)) {
    s = s.mid(2);
  }
  return s.toLower();
}

bool PathIsUnderRoot(const std::string& path, const std::string& root) {
  if (root.empty()) {
    return false;
  }
  std::string clean_root = root;
  while (clean_root.size() > 1 && clean_root.back() == '/') {
    clean_root.pop_back();
  }
  if (path == clean_root) {
    return true;
  }
  return path.size() > clean_root.size() && path.compare(0, clean_root.size(), clean_root) == 0 &&
         path[clean_root.size()] == '/';
}

void SetFromOp(StatusReply* s, const bridge::OpResult& r) {
  if (r.ok) {
    SetOk(s);
  } else {
    s->set_code(1);
    s->set_message(r.error.toStdString());
  }
}

// 阶段文案一律取自 CoreLib：接收端（dv transfer recv）直接调 dscc::transfer::StageText，
// 发送端经这里下发同一份文本，两个入口因此对同一阶段说同样的话。网关与浏览器
// 只负责显示，不再自带一套措辞。
std::string StageTextFor(int stage) {
  return dscc::transfer::StageText(static_cast<dscc::transfer::Stage>(stage));
}

// 取件码归一化。与 `dv transfer recv` 的 NormalizeRoomCode 同一条规则：只留
// 字母数字，把用户粘进来的 "A1B2-C3"、"dv transfer recv A1B2C3" 里的杂质剔掉。
// 两端必须同口径，否则同一个码在命令行能取、在 Web 上取不到。
std::string NormalizeRoomCode(const std::string& raw) {
  std::string code;
  for (char c : raw) {
    if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
      code.push_back(c);
    }
  }
  return code;
}

// 删除实例成功后，SDK 已卸载加密分区，但挂载点目录仍残留。
// 尽力清理：rmdir 仅删除空目录，若仍挂载或非空则原样保留，绝不误删数据。
// 挂载点一律问 CoreLib 要，不在这里拼字符串。
void RemoveMountPointDir(const dscc::InstanceInfo& instance) {
  const std::string owned_mount = daemon_convert::OwnedMountPointForCleanup(instance);
  if (!owned_mount.empty()) QDir().rmdir(QString::fromStdString(owned_mount));
}

// 数据卷不在本机时，为什么不能做这件事。措辞按两种成因分开：一种是这台机器
// 压根没有这块盘的绑定信息（多机登录同一账号，记录是同步下来的），另一种是
// 有绑定但盘现在没插着。
std::string LocalityRejectMessage(int locality, const std::string& action_text) {
  if (locality == daemon_convert::kLocalityNotOnThisMachine) {
    return "该实例的数据盘不在本机，无法" + action_text + "；请到持有该数据盘的机器上操作";
  }
  return "该实例的数据盘当前未连接，无法" + action_text + "；请接好磁盘后重试";
}

}  // namespace

// 启动/加白名单/删除都要求数据卷此刻就在本机：
//   - 启动要解锁并挂载这块盘；
//   - 加白名单最终要落到该实例的内核域上，没挂载就只是提交一条永远进不了内核的申请；
//   - 删除**必须**格式化磁盘分区，在没有盘的机器上执行会先删掉后端记录，
//     把另一台机器上的加密数据变成谁也管不到的孤儿。
// 挡在 RPC 层而不是各前端：dv 与 dvwebd 走的是同一批 RPC。
bool DvAgentServiceImpl::EnsureInstanceLocal(const dscc::InstanceInfo& info,
                                             const std::string& action_text, StatusReply* reply) {
  const int locality = daemon_convert::ProbeInstanceLocality(info);
  if (locality == daemon_convert::kLocalityAvailable) {
    return true;
  }
  reply->set_code(1);
  if (info.storage_mode == dscc::InstanceStorageMode::kDirectory) {
    reply->set_message(locality == daemon_convert::kLocalityNotOnThisMachine
                           ? "该目录实例在本机没有本地绑定，无法" + action_text
                           : "配置目录或原挂载当前不可用，无法" + action_text +
                                 "；请恢复原目录/挂载");
  } else {
    reply->set_message(LocalityRejectMessage(locality, action_text));
  }
  return false;
}

// 创建/启动实例、导入导出、申请白名单、审批放行，都要 trammel 模块在场才有保护可言；
// 模块缺失时这些操作照样能把卷解锁挂上，只是没有任何东西在拦。门禁放在会话校验和后端
// 请求之前：模块缺失时报的就是模块缺失，而不是半路上某一步的附带错误。dv 与 dvwebd
// 走同一批 RPC，挡在这里两边一起生效；CoreLib 的 OpTask 入口还有同一道检查兜底。
// 删除实例、移除白名单、驳回审批不经过这里——收回权限在任何状态下都必须能做。
bool DvAgentServiceImpl::EnsureKernelReady(StatusReply* reply) {
  dscc::Notification error;
  if (dscc::kernel::GetTrammelClient().CheckReady(error)) {
    return true;
  }
  reply->set_code(1);
  reply->set_message("内核安全模块未就绪，已拒绝本次操作：" +
                     error.DefaultText().trimmed().toStdString());
  return false;
}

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
    reply->set_message(bridge::kSessionExpiredMessage);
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
                             .arg(QString::fromUtf8(bridge::kSessionExpiredMessage), error)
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

daemon_convert::FillContext DvAgentServiceImpl::MakeFillContext() const {
  daemon_convert::FillContext ctx;
  const auto session = bridge::session_store::Load();
  if (session.has_value()) {
    ctx.current_user_id = session->user_id;
  }
  // 认证名 > 显示名 > 账号，解析不出交回空串由 FillContext 回落到 auth_user_id。
  // 与命令行 cli_support::ResolveDisplayName 同一套顺序——现在只此一处，网关与
  // 浏览器不再各写一遍。
  ctx.resolve_name = [this, session](const QString& auth_user_id) -> QString {
    if (session.has_value() && auth_user_id.trimmed() == session->user_id.trimmed()) {
      const QString name = !session->user_name.trimmed().isEmpty()
                               ? session->user_name.trimmed()
                               : session->display_name.trimmed();
      if (!name.isEmpty()) {
        return name;
      }
    }
    const auto info = bridge_.DetailVisibleUser(auth_user_id);
    if (!info.has_value()) {
      return QString();
    }
    if (!info->auth_user_name.trimmed().isEmpty()) return info->auth_user_name.trimmed();
    if (!info->display_name.trimmed().isEmpty()) return info->display_name.trimmed();
    return info->account.trimmed();
  };
  return ctx;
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
      // 同一账号在多台机器登录时，这里会看到别的机器上创建的实例——它们同步下来
      // 时既没有 disk_partition 也没有 volumn_id。照挂不误只会撞上一个含义不明的
      // "不是块设备"错误，然后每次登录重来一遍。数据卷不在本机就跳过：白名单也
      // 因此不会被重放到内核（没有挂载就拿不到 trammel domain id）。
      const int locality = daemon_convert::ProbeInstanceLocality(inst);
      if (locality != daemon_convert::kLocalityAvailable) {
        std::cerr << "dvagentd: 跳过实例 " << inst.instance_code.toStdString() << "："
                  << (locality == daemon_convert::kLocalityNotOnThisMachine
                          ? "本机无存储绑定（在其他设备上运行）"
                          : "本地存储或原挂载当前不可用")
                  << std::endl;
        continue;
      }
      int domain_id = 0;
      const auto result = bridge_.RecoverInstance(inst.instance_code, &domain_id);
      if (!result.ok) {
        std::cerr << "dvagentd: 恢复实例 " << inst.instance_code.toStdString()
                  << " 本机访问状态恢复失败: " << result.error.toStdString() << std::endl;
        continue;
      }
      if (domain_id > 0) {
        monitor_.Register(inst.instance_code.toStdString(), domain_id,
                          dscc::storage::RootPathForInstance(inst));
      }
    }
  }
  (void)InstanceRootBindings();
}

void DvAgentServiceImpl::RestoreSession() {
  std::lock_guard<std::mutex> lock(op_mutex_);
  executor_.RunVoid([this]() {
    const auto session = bridge::session_store::Load();
    if (!session.has_value() || !session->IsValid()) {
      return;
    }
    // 启动期自动恢复只接管未过期的会话；已过期 JWT 跳过恢复与 OpenBao 凭证
    // 解析，等待用户重新执行 dv auth login 后由 Login() 触发恢复。
    if (bridge::IsJwtExpired(session->access_token)) {
      std::cerr << "dvagentd: 本地会话令牌已过期，跳过启动期自动恢复，请重新执行 dv auth login"
                << std::endl;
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
    // 这里是在用请求重建 Session 去覆写 session.json：客户端送来什么就得存
    // 什么，漏读一个字段等于登录成功的瞬间把它从磁盘上抹掉。还原与填充是
    // bridge/session_proto.h 里对称的一对，不在两处各抄一遍。
    const bridge::Session session = bridge::SessionFromLoginRequest(*req);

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
    reconciled_ = false;
    ClearCachedRoots();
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
  // 过期同样是"登录态无效"，只是原因不同：身份照常回填（调用方要拿它区分
  // "尚无会话"与"会话已过期"，也要用它显示是谁的登录过期了），但状态必须
  // 如实报 code=3，否则会话过期后 whoami 类查询会一直宣称已登录。
  if (bridge::IsJwtExpired(session->access_token)) {
    reply->set_expired(true);
    reply->mutable_status()->set_code(3);
    reply->mutable_status()->set_message(bridge::kSessionExpiredMessage);
    return grpc::Status::OK;
  }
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
    // token 过期时后端会拒绝欠费查询，报出的"欠费检查失败"会掩盖真实原因；
    // 与命令行侧 CommandParser::EnsureCommandAllowedByArrears 保持同一口径。
    if (bridge::IsJwtExpired(session->access_token)) {
      reply->set_code(3);
      reply->set_message(bridge::kSessionExpiredMessage);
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
      Fill(reply->add_domains(), d, MakeFillContext());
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
    Fill(reply->mutable_domain(), *domain, MakeFillContext());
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
        Fill(reply->mutable_domain(), *created, MakeFillContext());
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
      Fill(reply->add_instances(), i, MakeFillContext());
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
    Fill(reply->mutable_instance(), *inst, MakeFillContext());
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::CreateInstance(grpc::ServerContext*,
                                                const dvagent::v1::CreateInstanceRequest* req,
                                                dvagent::v1::InstanceReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!daemon_convert::IsValidInstanceCreateStorage(req->info())) {
      reply->mutable_status()->set_code(2);
      reply->mutable_status()->set_message("无效的实例存储模式或磁盘/目录字段组合");
      return grpc::Status::OK;
    }
    if (!EnsureKernelReady(reply->mutable_status()) || !EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    dscc::InstanceInfo info = daemon_convert::ToInstanceInfo(req->info());
    QString instance_code;
    const auto result = bridge_.CreateInstance(
        info, QString::fromStdString(req->whitelist_path()), req->expire_date_ms(),
        daemon_convert::FromProto(req->argv_whitelist()), &instance_code);
    SetFromOp(reply->mutable_status(), result);
    if (result.ok) {
      bridge_.SyncData();
      (void)InstanceRootBindings();
      const auto created = bridge_.DetailInstance(instance_code);
      if (created.has_value()) {
        Fill(reply->mutable_instance(), *created, MakeFillContext());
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
    if (!EnsureKernelReady(reply->mutable_status()) || !EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    const QString instance_code = QString::fromStdString(req->instance_code());
    // 一次查询同时供本机可用性判定与下面的"已在运行"分支使用。
    const auto existing = bridge_.DetailInstance(instance_code);
    if (existing.has_value() && !EnsureInstanceLocal(*existing, "启动", reply->mutable_status())) {
      return grpc::Status::OK;
    }

    // Already-"running" instance: the only thing start can still do is heal
    // the on-machine state (remount after a reboot). Idempotent: succeeds
    // without touching anything when the mount is intact, and never calls
    // /api/instance/run again.
    if (existing.has_value() && existing->instance_status == bridge::kInstanceStatusRunning) {
      int domain_id = 0;
      const auto result = bridge_.RecoverInstance(instance_code, &domain_id);
      SetFromOp(reply->mutable_status(), result);
      if (result.ok) {
        if (domain_id > 0) {
          monitor_.Register(instance_code.toStdString(), domain_id,
                            dscc::storage::RootPathForInstance(*existing));
        }
        const auto inst = bridge_.DetailInstance(instance_code);
        if (inst.has_value()) {
          Fill(reply->mutable_instance(), *inst, MakeFillContext());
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
        Fill(reply->mutable_instance(), *inst, MakeFillContext());
        // Register the running instance so kernel events (which carry the
        // kernel domain_id) can be attributed to it by InstanceMonitor.
        if (inst->domain_id > 0) {
          monitor_.Register(inst->instance_code.toStdString(), inst->domain_id,
                            dscc::storage::RootPathForInstance(*inst));
        }
      }
      (void)InstanceRootBindings();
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
    const QString instance_code = QString::fromStdString(req->instance_code());
    // 只挡"运行中"的实例：CoreLib 的 DeleteInstance 仅在 was_running 时才回收
    // 磁盘（卸载 + 关映射 + 重新格式化），其余状态下磁盘从未被动过。而它是先调
    // /api/instance/delete、再"尽力而为"地格式化——在没有这块盘的机器上执行，
    // 后端记录已经删掉，另一台机器上的加密数据就此没人管得到。
    // 创建失败的记录例外：它只删本地行，压根不碰磁盘。
    const auto existing = bridge_.DetailInstance(instance_code);
    if (existing.has_value() && existing->instance_status == bridge::kInstanceStatusRunning &&
        !bridge::IsInstanceCreateFailed(*existing) &&
        !daemon_convert::CanReleaseUnavailableDirectory(*existing) &&
        !EnsureInstanceLocal(*existing, "删除", reply)) {
      return grpc::Status::OK;
    }
    const auto result = bridge_.DeleteInstance(instance_code);
    SetFromOp(reply, result);
    if (result.ok) {
      monitor_.Unregister(req->instance_code());
      if (existing.has_value()) RemoveMountPointDir(*existing);
      (void)InstanceRootBindings();
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::AddWhitelist(grpc::ServerContext*,
                                              const dvagent::v1::WhitelistRequest* req,
                                              dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureKernelReady(reply) || !EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    const QString instance_code = QString::fromStdString(req->instance_code());
    const auto existing = bridge_.DetailInstance(instance_code);
    if (existing.has_value() && !EnsureInstanceLocal(*existing, "加白名单", reply)) {
      return grpc::Status::OK;
    }
    const auto result = bridge_.AddWhitelistToInstance(
        instance_code, QString::fromStdString(req->file_path()), req->expire_date_ms(),
        daemon_convert::FromProto(req->argv_whitelist()),
        QString::fromStdString(req->apply_reason()));
    SetFromOp(reply, result);
    // 申请创建接口只说明服务端已受理；命令行、依赖和 filePath 要等下一轮
    // CoreLib 同步才会完整落入本地缓存。成功响应必须等到这里，WebUI 收到它后
    // 刷新便能直接读取完整记录，而不需要按时间猜测后端何时同步完。
    if (result.ok) {
      bridge_.SyncData();
      dvagent::v1::DataChangeEvent ev;
      ev.set_kind("data_updated");
      dispatcher_.OnDataChange(ev);
    }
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
    // 和 AddWhitelist 同一道关：移除要同步删掉内核条目，而内核里的安全域只在
    // 本机挂载着时才存在。放行一个远端卷的移除，等于把本地内核条目留在原地却
    // 告诉用户已经删掉了。
    const QString instance_code = QString::fromStdString(req->instance_code());
    const auto existing = bridge_.DetailInstance(instance_code);
    if (existing.has_value() && !EnsureInstanceLocal(*existing, "移除白名单", reply)) {
      return grpc::Status::OK;
    }
    const auto result = bridge_.RemoveWhitelistFromInstance(
        instance_code, QString::fromStdString(req->file_code()));
    SetFromOp(reply, result);
    if (result.ok) {
      dvagent::v1::DataChangeEvent ev;
      ev.set_kind("data_updated");
      dispatcher_.OnDataChange(ev);
    }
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
    // 放行把访问权交出去，驳回只会收回，所以只拦放行。
    if ((req->approved() && !EnsureKernelReady(reply)) || !EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    const auto result = bridge_.AuditRequest(
        QString::fromStdString(req->audit_code()), QString::fromStdString(req->file_code()),
        req->approved(), QString::fromStdString(req->reason()));
    SetFromOp(reply, result);
    if (result.ok) {
      bridge_.SyncData();
    }
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::AuditInstanceRequest(grpc::ServerContext*,
                                                      const dvagent::v1::AuditInstanceDecision* req,
                                                      dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if ((req->approved() && !EnsureKernelReady(reply)) || !EnsureSession(reply)) {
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
    auto fail_with = [writer](int code, const std::string& msg) -> grpc::Status {
      dvagent::v1::Progress p;
      p.set_finished(true);
      p.mutable_status()->set_code(code);
      p.mutable_status()->set_message(msg);
      writer->Write(p);
      return grpc::Status::OK;
    };
    dvagent::v1::StatusReply gate;
    if (!EnsureSession(&gate)) {
      return fail_with(gate.code(), gate.message());
    }

    // 1. 源路径安全校验：普通文件、非系统/凭据禁区、严禁位于任何安全域实例内。
    std::string canonical_src;
    int src_err_code = 0;
    std::string src_err;
    if (!fs_browser::ValidateRegularSourceFile(req->src_file(), &canonical_src, &src_err_code,
                                               &src_err)) {
      return fail_with(src_err_code, src_err);
    }
    const auto bindings = InstanceRootBindings();
    std::string matched_inst;
    if (IsPathInAnyDomain(canonical_src, bindings, &matched_inst)) {
      return fail_with(4, "安全域实例内文件禁止直接加密导出，请使用导出审批流程");
    }

    // 2. 权威目标安全域与公钥核验：始终以守护进程查得的 domain_pub_key 为准。
    const QString domain_code = QString::fromStdString(req->domain_code()).trimmed();
    if (domain_code.isEmpty()) {
      return fail_with(2, "请提供目标安全域编号");
    }
    const auto domain = bridge_.DetailDomain(domain_code);
    if (!domain.has_value()) {
      return fail_with(5, "未找到目标安全域: " + domain_code.toStdString());
    }
    if (bridge::IsDomainInactive(*domain)) {
      return fail_with(7, "目标安全域当前不可写入，无法加密文件");
    }
    const QString auth_pub_key = domain->domain_pub_key.trimmed();
    if (auth_pub_key.isEmpty()) {
      return fail_with(7, "目标安全域缺少公钥，无法加密文件");
    }
    const QString caller_pub_key = QString::fromStdString(req->public_key()).trimmed();
    if (!caller_pub_key.isEmpty() &&
        NormalizePublicKeyHex(caller_pub_key) != NormalizePublicKeyHex(auth_pub_key)) {
      return fail_with(4, "传入公钥与目标安全域公钥不一致");
    }

    // 3. 目标路径解析与写保护：禁止写入系统执行/持久化目录与安全域，禁止覆盖已有文件/软链。
    const QString target_raw = dscc::crypto::ResolveSealedTargetPath(
        QString::fromStdString(canonical_src), QString::fromStdString(req->dst_file()));
    if (target_raw.isEmpty()) {
      return fail_with(2, "无法确定加密输出路径");
    }
    std::string canonical_target;
    int dst_err_code = 0;
    std::string dst_err;
    if (!fs_browser::ValidateWriteTargetFile(target_raw.toStdString(), &canonical_target,
                                             &dst_err_code, &dst_err)) {
      return fail_with(dst_err_code, dst_err);
    }
    if (IsPathInAnyDomain(canonical_target, bindings, &matched_inst)) {
      return fail_with(4, "加密输出路径不能位于安全域实例目录内");
    }
    const QString target = QString::fromStdString(canonical_target);
    QDir target_parent = QFileInfo(target).absoluteDir();
    if (!target_parent.exists() && !target_parent.mkpath(QStringLiteral("."))) {
      return fail_with(1, "无法创建输出目录: " + target_parent.absolutePath().toStdString());
    }

    auto progress = [writer](quint64 done, quint64 total) {
      dvagent::v1::Progress p;
      p.set_processed_bytes(done);
      p.set_total_bytes(total);
      p.set_finished(false);
      writer->Write(p);
    };
    const auto result =
        bridge_.EncryptFile(QString::fromStdString(canonical_src), target, auth_pub_key, progress);

    dscc::EncryptRecordInfo record;
    record.domain_code = domain_code;
    record.src_path = QString::fromStdString(canonical_src);
    record.dst_path = target;
    record.size = static_cast<uint64_t>(std::max<qint64>(0, QFileInfo(target).size()));
    record.created_at = static_cast<uint64_t>(QDateTime::currentSecsSinceEpoch());
    record.ok = result.ok;
    record.error = result.ok ? QString() : result.error;
    bridge_.AddEncryptRecord(record);

    dvagent::v1::Progress fin;
    fin.set_finished(true);
    fin.set_result_path(canonical_target);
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
    if (!EnsureKernelReady(&gate) || !EnsureSession(&gate)) {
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
    std::string canonical_src;
    int src_err_code = 0;
    std::string src_err;
    if (!fs_browser::ValidateRegularSourceFile(req->file_path(), &canonical_src, &src_err_code,
                                               &src_err)) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      p.mutable_status()->set_code(src_err_code);
      p.mutable_status()->set_message(src_err);
      writer->Write(p);
      return grpc::Status::OK;
    }
    const auto bindings = InstanceRootBindings();
    std::string matched_src_inst;
    if (IsPathInAnyDomain(canonical_src, bindings, &matched_src_inst)) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      p.mutable_status()->set_code(4);
      p.mutable_status()->set_message("禁止从安全域实例目录直接导入文件，请先完成导出审批");
      writer->Write(p);
      return grpc::Status::OK;
    }
    const auto instance = bridge_.DetailInstance(QString::fromStdString(req->instance_code()));
    if (!instance.has_value() || !EnsureInstanceLocal(*instance, "导入", &gate)) {
      if (!instance.has_value()) {
        gate.set_code(5);
        gate.set_message("未找到实例");
      }
    } else {
      const auto root = dscc::storage::ResolveInstancePath(
          dscc::storage::RootPathForInstance(*instance), InstanceRootBindings());
      if (root.instance_code != req->instance_code() ||
          !(root.mounted ||
            (root.storage_mode == dscc::InstanceStorageMode::kDirectory && root.access_active))) {
        gate.set_code(7);
        gate.set_message("导入目标实例未启用访问控制");
      }
    }
    if (gate.code() != 0) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      *p.mutable_status() = gate;
      writer->Write(p);
      return grpc::Status::OK;
    }
    const auto result =
        bridge_.ImportFileToInstance(QString::fromStdString(req->instance_code()),
                                     QString::fromStdString(canonical_src), progress);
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
    if (!EnsureKernelReady(&gate) || !EnsureSession(&gate)) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      *p.mutable_status() = gate;
      writer->Write(p);
      return grpc::Status::OK;
    }
    const auto source =
        dscc::storage::ResolveInstancePath(req->file_path(), InstanceRootBindings());
    if (source.instance_code != req->instance_code() ||
        !(source.mounted ||
          (source.storage_mode == dscc::InstanceStorageMode::kDirectory && source.access_active))) {
      dvagent::v1::Progress p;
      p.set_finished(true);
      p.mutable_status()->set_code(7);
      p.mutable_status()->set_message("导出源不在已启用访问控制的实例根内（拒绝目录外软链接）");
      writer->Write(p);
      return grpc::Status::OK;
    }
    // Pass the canonical attributed source, not the caller's symlink spelling.
    const auto result = bridge_.ExportFileFromInstance(
        QString::fromStdString(req->instance_code()), QString::fromStdString(source.canonical_path),
        QString::fromStdString(req->apply_reason()));
    if (result.ok) {
      bridge_.SyncData();
      dvagent::v1::DataChangeEvent ev;
      ev.set_kind("data_updated");
      dispatcher_.OnDataChange(ev);
    }
    dvagent::v1::Progress fin;
    fin.set_finished(true);
    SetFromOp(fin.mutable_status(), result);
    writer->Write(fin);
    return grpc::Status::OK;
  });
}

// ---- realtime streams (no bridge access; run directly on the gRPC thread) ----

// 实时流的心跳周期。与 TransferManager::Watch、/api/jobs/{id}/events 取同一个值：
// 这三处面对的是同一个问题——一条长连接可能很久没有业务数据要发，而"多久没收到
// 字节"正是 gRPC 对端、dvwebd 的 SSE sink、SSH 端口转发和反向代理判活的唯一依据。
//
// 心跳不只是防止上游按空闲掐断，更关键的是：**只有发生写操作，才能发现对端已经
// 走了**。订阅方（dvwebd）把 writer->Write 的失败当作"收摊"信号，若一条流长期
// 零写入，它就会一直卡在 Read 上，连带 httplib 的工作线程和已 accept 的 socket
// 一起永久泄漏。
constexpr int kStreamHeartbeatMs = 2000;

grpc::Status DvAgentServiceImpl::StreamEvents(grpc::ServerContext* ctx,
                                              const dvagent::v1::StreamEventsRequest* req,
                                              grpc::ServerWriter<dvagent::v1::Event>* writer) {
  auto sub = dispatcher_.AddSubscriber(req->domain_id());
  dvagent::v1::Event ev;
  auto last_write = std::chrono::steady_clock::now();
  while (!ctx->IsCancelled()) {
    if (sub->WaitPop(&ev, 500)) {
      if (!writer->Write(ev)) {
        break;  // client disconnected
      }
      last_write = std::chrono::steady_clock::now();
      continue;
    }
    // WaitPop 超时：没有内核事件。空闲域可能几小时都走到这里，故按周期补心跳。
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_write).count() <
        kStreamHeartbeatMs) {
      continue;
    }
    dvagent::v1::Event beat;
    beat.set_heartbeat(true);
    if (!writer->Write(beat)) {
      break;  // client disconnected
    }
    last_write = now;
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
  auto last_write = std::chrono::steady_clock::now();
  while (!ctx->IsCancelled()) {
    const auto st = monitor_.Get(code);
    // 一个稳定运行、无人访问的实例可以长时间既不变 state 也不变 last_event_ts，
    // 只按"有变化"下推等于永久静默，故与 StreamEvents 同样补心跳。
    const auto now = std::chrono::steady_clock::now();
    const bool heartbeat_due =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - last_write).count() >=
        kStreamHeartbeatMs;
    dvagent::v1::InstanceStatus out;
    out.set_instance_code(code);
    if (st.has_value()) {
      out.set_domain_id(st->domain_id);
      out.set_mount_point(st->mount_point);
      out.set_state(st->state == InstanceMonitor::State::kRunning
                        ? dvagent::v1::InstanceStatus::RUNNING
                        : dvagent::v1::InstanceStatus::STOPPED);
      out.set_last_event_ts(st->last_event_ts);
      const bool changed =
          first || st->last_event_ts != last_ts || static_cast<int>(st->state) != last_state;
      if (changed || heartbeat_due) {
        // 心跳帧照样带着当前真实状态，只是订阅方可据此知道"这帧不是状态变化"。
        out.set_heartbeat(!changed);
        if (!writer->Write(out)) {
          break;
        }
        last_ts = st->last_event_ts;
        last_state = static_cast<int>(st->state);
        first = false;
        last_write = now;
      }
    } else if (first || heartbeat_due) {
      out.set_state(dvagent::v1::InstanceStatus::STOPPED);
      out.set_heartbeat(!first);
      if (!writer->Write(out)) {
        break;
      }
      first = false;
      last_write = now;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
  return grpc::Status::OK;
}

grpc::Status DvAgentServiceImpl::StreamDataChanges(
    grpc::ServerContext* ctx, const dvagent::v1::Empty*,
    grpc::ServerWriter<dvagent::v1::DataChangeEvent>* writer) {
  auto sub = dispatcher_.AddDataChangeSubscriber();
  dvagent::v1::DataChangeEvent ev;
  auto last_write = std::chrono::steady_clock::now();
  while (!ctx->IsCancelled()) {
    if (sub->WaitPop(&ev, 500)) {
      if (!writer->Write(ev)) {
        break;
      }
      last_write = std::chrono::steady_clock::now();
      continue;
    }
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_write).count() <
        kStreamHeartbeatMs) {
      continue;
    }
    dvagent::v1::DataChangeEvent beat;
    beat.set_heartbeat(true);
    if (!writer->Write(beat)) {
      break;
    }
    last_write = now;
  }
  dispatcher_.RemoveDataChangeSubscriber(sub);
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
    reply->set_message(bridge::kSessionExpiredMessage);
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

  const QString signaling_url =
      QString::fromStdString(cli_config::CurrentProfile().transfer_signal_url);
  if (signaling_url.isEmpty()) {
    reply->mutable_status()->set_code(7);
    reply->mutable_status()->set_message("当前环境未配置文件传输信令服务");
    return grpc::Status::OK;
  }
  std::string canonical_src;
  int src_err_code = 0;
  std::string src_err;
  if (!fs_browser::ValidateRegularSourceFile(req->file_path(), &canonical_src, &src_err_code,
                                             &src_err)) {
    reply->mutable_status()->set_code(src_err_code);
    reply->mutable_status()->set_message(src_err);
    return grpc::Status::OK;
  }
  if (!fs_browser::IsSealedFileName(canonical_src)) {
    reply->mutable_status()->set_code(2);
    reply->mutable_status()->set_message("点对点传输仅允许发送 .sealed 加密文件");
    return grpc::Status::OK;
  }
  std::string matched_inst;
  if (IsPathInAnyDomain(canonical_src, SnapshotDomainBindingsForCheck(), &matched_inst)) {
    reply->mutable_status()->set_code(4);
    reply->mutable_status()->set_message("安全域实例内文件禁止直接传输外发，请先完成导出审批");
    return grpc::Status::OK;
  }

  QString error;
  const std::string transfer_id = TransferManager::Instance().Start(
      QString::fromStdString(canonical_src), QString::fromStdString(req->domain_code()),
      signaling_url, cli_config::CurrentEnvId() == QStringLiteral("test"), &error);
  if (transfer_id.empty()) {
    reply->mutable_status()->set_code(7);
    reply->mutable_status()->set_message(error.toStdString());
    return grpc::Status::OK;
  }
  reply->set_transfer_id(transfer_id);
  SetOk(reply->mutable_status());
  return grpc::Status::OK;
}

// ---- 后台文件传输（接收端，仅 Web）----
//
// 落盘文件属 root：守护进程就是以 root 跑的。这与 Web 端的加密产物、导入产物
// 归属一致，不是这里新开的口子；命令行取件仍走 dv 自己的进程，文件属调用用户。
grpc::Status DvAgentServiceImpl::StartReceive(grpc::ServerContext*,
                                              const dvagent::v1::RecvFileRequest* req,
                                              dvagent::v1::StartTransferReply* reply) {
  if (!HasLiveSession(reply->mutable_status())) {
    return grpc::Status::OK;
  }

  const QString signaling_url =
      QString::fromStdString(cli_config::CurrentProfile().transfer_signal_url);
  if (signaling_url.isEmpty()) {
    reply->mutable_status()->set_code(7);
    reply->mutable_status()->set_message("当前环境未配置文件传输信令服务");
    return grpc::Status::OK;
  }

  const std::string room_code = NormalizeRoomCode(req->room_code());
  if (room_code.empty()) {
    reply->mutable_status()->set_code(2);
    reply->mutable_status()->set_message("请提供取件码（数据安全柜加密文件后生成的 6 位码）");
    return grpc::Status::OK;
  }

  // 落盘目录：空则使用专用下载目录（<HOME>/dv-downloads，0700）。
  // 必须在 realpath 之后判定写禁区与安全域归属，禁止落盘至系统执行/持久化目录
  // 或任何安全域实例目录内。
  std::string output_dir = req->output_dir();
  if (QString::fromStdString(output_dir).trimmed().isEmpty()) {
    output_dir = fs_browser::DefaultReceiveDir();
    if (output_dir.empty()) {
      reply->mutable_status()->set_code(4);
      reply->mutable_status()->set_message("无法准备默认下载目录");
      return grpc::Status::OK;
    }
  }
  output_dir = fs_browser::CanonicalizePath(output_dir);
  struct stat dir_st {};
  if (::stat(output_dir.c_str(), &dir_st) != 0 || !S_ISDIR(dir_st.st_mode)) {
    reply->mutable_status()->set_code(5);
    reply->mutable_status()->set_message("保存目录不存在: " + output_dir);
    return grpc::Status::OK;
  }
  const QFileInfo dir_info(QString::fromStdString(output_dir));
  if (fs_browser::IsWriteDeniedPath(output_dir) || !dir_info.isWritable()) {
    reply->mutable_status()->set_code(4);
    reply->mutable_status()->set_message("保存目录不可写入或位于系统受限路径: " + output_dir);
    return grpc::Status::OK;
  }
  std::string matched_inst;
  if (IsPathInAnyDomain(output_dir, SnapshotDomainBindingsForCheck(), &matched_inst)) {
    reply->mutable_status()->set_code(4);
    reply->mutable_status()->set_message("保存目录不能位于安全域实例目录内");
    return grpc::Status::OK;
  }

  QString error;
  const std::string transfer_id = TransferManager::Instance().StartReceive(
      QString::fromStdString(room_code), QString::fromStdString(output_dir), signaling_url,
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
        frame.set_stage_text(StageTextFor(snapshot.stage));
        frame.set_room_code(snapshot.room_code.toStdString());
        frame.set_file_name(snapshot.file_name.toStdString());
        frame.set_processed_bytes(snapshot.processed);
        frame.set_total_bytes(snapshot.total);
        frame.set_direction(snapshot.direction);
        // 接收端的落盘路径要等收完才有，但每一帧都带上：中途挂载的观察者不需要
        // 回放缓冲，理由同 room_code。
        if (snapshot.direction == kTransferDirectionRecv) {
          frame.set_file_path(snapshot.file_path.toStdString());
        }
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
    out->set_stage_text(StageTextFor(snapshot.stage));
    out->set_processed_bytes(snapshot.processed);
    out->set_total_bytes(snapshot.total);
    out->set_started_at(snapshot.started_at);
    out->set_direction(snapshot.direction);
    out->set_output_dir(snapshot.output_dir.toStdString());
  }
  SetOk(reply->mutable_status());
  return grpc::Status::OK;
}

// ---- 本地操作记录 ----

// 流水现在住在 CoreLib 的 domain.db 里（见 dscc/core/db/table/record_ops.h），
// 因此这几个处理器与其它业务查询一样必须进 executor_ + op_mutex_——它们不再是
// 从一个独立 SQLite 库里直接读。代价是会排在一个正在跑的加密作业后面，收益是
// 流水与安全域/实例同库同事务语义，且控制台复用同一份实现。

grpc::Status DvAgentServiceImpl::ListEncryptRecords(
    grpc::ServerContext*, const dvagent::v1::ListEncryptRecordsRequest* req,
    dvagent::v1::EncryptRecordListReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    for (const dscc::EncryptRecordInfo& record :
         bridge_.ListEncryptRecords(QString::fromStdString(req->domain_code()), req->limit())) {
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
  });
}

grpc::Status DvAgentServiceImpl::ListTransferRecords(
    grpc::ServerContext*, const dvagent::v1::ListTransferRecordsRequest* req,
    dvagent::v1::TransferRecordListReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    for (const dscc::TransferRecordInfo& record : bridge_.ListTransferRecords(req->limit())) {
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
  });
}

grpc::Status DvAgentServiceImpl::DeleteTransferRecord(grpc::ServerContext*,
                                                      const dvagent::v1::TransferRecordRef* req,
                                                      dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    if (!bridge_.DeleteTransferRecord(req->id())) {
      reply->set_code(5);
      reply->set_message("未找到传输记录");
      return grpc::Status::OK;
    }
    SetOk(reply);
    return grpc::Status::OK;
  });
}

bool DvAgentServiceImpl::WriteTransferRecord(const TransferRecordUpdate& update) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> bool {
    // 刻意不走 EnsureSession：那会在没有会话时去做一次完整的登录态重建，而这里
    // 只是补一条流水。会话没就绪就直接放弃这一条。
    if (!bridge_.Ready()) {
      return false;
    }
    dscc::TransferRecordInfo record;
    record.transfer_id = update.transfer_id;
    // Web 端的取件也归 TransferManager，这条流水因此可能是接收方向——不能再
    // 按「凡是从这里进来的都是发送」硬编码。
    record.direction = update.direction == kTransferDirectionRecv ? dscc::kTransferDirectionRecv
                                                                  : dscc::kTransferDirectionSend;
    record.file_path = update.file_path;
    record.file_name = update.file_name;
    record.size = update.size;
    record.bytes = update.bytes;
    record.room_code = update.room_code;
    record.domain_code = update.domain_code;
    record.started_at = static_cast<uint64_t>(std::max<int64_t>(0, update.started_at));
    record.finished_at = static_cast<uint64_t>(std::max<int64_t>(0, update.finished_at));
    record.status = static_cast<uint32_t>(update.status);
    record.error = update.error;
    return bridge_.UpsertTransferRecord(record);
  });
}

grpc::Status DvAgentServiceImpl::RecordTransfer(grpc::ServerContext*,
                                                const dvagent::v1::RecordTransferRequest* req,
                                                dvagent::v1::StatusReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply)) {
      return grpc::Status::OK;
    }
    dscc::TransferRecordInfo record;
    // 接收端没有 transfer_id：取件全程在 dv 进程内完成，守护进程并未参与，只是事后
    // 收到这条回填。空 transfer_id 不参与 Upsert 的合并，每次都是新行。
    record.direction = dscc::kTransferDirectionRecv;
    record.file_path = QString::fromStdString(req->file_path());
    record.file_name = QString::fromStdString(req->file_name());
    record.size = req->size();
    record.bytes = req->ok() ? req->size() : 0;
    record.room_code = QString::fromStdString(req->room_code());
    record.instance_code = QString::fromStdString(req->instance_code());
    const uint64_t now = static_cast<uint64_t>(QDateTime::currentSecsSinceEpoch());
    record.started_at = now;
    record.finished_at = now;
    record.status = req->ok() ? dscc::kTransferStatusOk : dscc::kTransferStatusFailed;
    record.error = QString::fromStdString(req->error());
    bridge_.UpsertTransferRecord(record);
    SetOk(reply);
    return grpc::Status::OK;
  });
}

// ---- 服务端文件浏览（不碰 CoreLib，直接在 gRPC 线程上跑）----

std::vector<dscc::storage::InstanceRootBinding> DvAgentServiceImpl::InstanceRootBindings() {
  std::vector<dscc::storage::InstanceRootBinding> roots;
  for (const auto& domain : bridge_.ListDomains()) {
    for (const auto& instance : bridge_.ListInstances(domain.domain_code)) {
      if (daemon_convert::ProbeInstanceLocality(instance) !=
          daemon_convert::kLocalityNotOnThisMachine) {
        roots.push_back(dscc::storage::RootBindingForInstance(instance));
      }
    }
  }
  UpdateCachedRoots(roots);
  return roots;
}

void DvAgentServiceImpl::UpdateCachedRoots(
    const std::vector<dscc::storage::InstanceRootBinding>& roots) {
  std::lock_guard<std::mutex> lock(roots_mutex_);
  cached_roots_ = roots;
  roots_initialized_ = true;
}

void DvAgentServiceImpl::ClearCachedRoots() {
  std::lock_guard<std::mutex> lock(roots_mutex_);
  cached_roots_.clear();
  roots_initialized_ = false;
}

std::vector<dscc::storage::InstanceRootBinding>
DvAgentServiceImpl::SnapshotDomainBindingsForCheck() {
  {
    std::lock_guard<std::mutex> lock(roots_mutex_);
    if (roots_initialized_) {
      return cached_roots_;
    }
  }
  std::lock_guard<std::mutex> op_lock(op_mutex_);
  return executor_.Run([&]() -> std::vector<dscc::storage::InstanceRootBinding> {
    dvagent::v1::StatusReply ignored;
    if (!EnsureSession(&ignored)) {
      return {};
    }
    return InstanceRootBindings();
  });
}

bool DvAgentServiceImpl::IsPathInAnyDomain(
    const std::string& canonical_path,
    const std::vector<dscc::storage::InstanceRootBinding>& bindings,
    std::string* matched_instance) const {
  if (canonical_path.empty()) {
    return false;
  }
  const auto by_bindings = dscc::storage::ResolveInstancePath(canonical_path, bindings);
  if (!by_bindings.instance_code.empty()) {
    if (matched_instance) *matched_instance = by_bindings.instance_code;
    return true;
  }
  const auto by_mount = dscc::storage::ResolveInstancePath(canonical_path);
  if (!by_mount.instance_code.empty()) {
    if (matched_instance) *matched_instance = by_mount.instance_code;
    return true;
  }
  for (const auto& binding : bindings) {
    if (binding.root_path.empty()) {
      continue;
    }
    const std::string clean_root = fs_browser::CanonicalizePath(binding.root_path);
    if (PathIsUnderRoot(canonical_path, clean_root)) {
      if (matched_instance) *matched_instance = binding.instance_code;
      return true;
    }
  }
  for (const std::string& mount_point : monitor_.ActiveMountPoints()) {
    const std::string clean_root = fs_browser::CanonicalizePath(mount_point);
    if (PathIsUnderRoot(canonical_path, clean_root)) {
      if (matched_instance) *matched_instance = clean_root;
      return true;
    }
  }
  return false;
}

// Directory roots cannot be inferred from /mnt. Snapshot current-user roots
// on the serialized bridge executor, never on a gRPC dispatch thread.
grpc::Status DvAgentServiceImpl::ResolvePath(grpc::ServerContext*,
                                             const dvagent::v1::ResolvePathRequest* req,
                                             dvagent::v1::ResolvePathReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) return grpc::Status::OK;
    const auto info = dscc::storage::ResolveInstancePath(req->path(), InstanceRootBindings());
    reply->set_canonical_path(info.canonical_path);
    reply->set_instance_code(info.instance_code);
    reply->set_mount_point(info.mount_point);
    reply->set_mounted(info.mounted);
    reply->set_is_mount_root(info.is_mount_root);
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

grpc::Status DvAgentServiceImpl::ResolveArgvWhitelist(
    grpc::ServerContext*, const dvagent::v1::ResolveArgvWhitelistRequest* req,
    dvagent::v1::ResolveArgvWhitelistReply* reply) {
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    bridge::ArgvWhitelistInput input;
    for (const auto& arg : req->argv()) {
      input.argv.push_back(arg);
    }
    input.allow_extra_args = req->allow_extra_args();
    for (const int32_t index : req->arg_file_indexes()) {
      input.file_indexes.push_back(static_cast<int>(index));
    }
    for (const int32_t index : req->no_arg_file_indexes()) {
      input.no_file_indexes.push_back(static_cast<int>(index));
    }
    input.exec_path_override = req->exec_path_override();

    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    if (!parse.ok) {
      reply->mutable_status()->set_code(2);
      reply->mutable_status()->set_message(parse.error);
      return grpc::Status::OK;
    }
    reply->set_exec_path(parse.exec_path);
    auto* wl = reply->mutable_argv_whitelist();
    for (const QString& arg : parse.spec.argv) {
      wl->add_argv(arg.toStdString());
    }
    wl->set_match_mode(static_cast<uint32_t>(parse.spec.match_mode));
    for (const int index : parse.spec.arg_file_indexes) {
      wl->add_arg_file_indexes(static_cast<uint32_t>(index));
    }
    for (const int index : parse.auto_detected_file_indexes) {
      reply->add_auto_detected_file_indexes(static_cast<uint32_t>(index));
    }
    for (const int index : parse.relative_path_indexes) {
      reply->add_relative_path_indexes(static_cast<uint32_t>(index));
    }
    SetOk(reply->mutable_status());
    return grpc::Status::OK;
  });
}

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
  std::lock_guard<std::mutex> lock(op_mutex_);
  return executor_.Run([&]() -> grpc::Status {
    if (!EnsureSession(reply->mutable_status())) {
      return grpc::Status::OK;
    }
    // 分区一旦被安全域实例记录占用就不能再选，即便它还没启动过——加密盘要到 start
    // 才初始化，fs_browser 按完整探测判定的"未挂载、无子设备"在这种情况下看着
    // 就是一块空盘。已拒绝、已结束、已过期的实例不再占用磁盘（从未使用或已清理），
    // 不算占用；其余状态（含创建失败的本地占位记录）都保留占用，跟 dv instance create
    // 里 EnsureNoCreateFailedConflict 的口径一致，避免选择器放行一块创建时又会被挡住的盘。
    std::map<std::string, std::string> occupied_by;
    for (const dscc::DomainInfo& domain : bridge_.ListDomains()) {
      for (const dscc::InstanceInfo& instance : bridge_.ListInstances(domain.domain_code)) {
        if (instance.storage_mode != dscc::InstanceStorageMode::kEncryptedDevice) continue;
        const std::string disk = instance.disk_partition.trimmed().toStdString();
        if (disk.empty() || instance.instance_status == bridge::kInstanceStatusRejected ||
            instance.instance_status == bridge::kInstanceStatusEnded ||
            instance.instance_status == bridge::kInstanceStatusExpired) {
          continue;
        }
        occupied_by.emplace(disk, instance.instance_code.toStdString());
      }
    }
    std::string discovery_error;
    const auto devices = fs_browser::ListBlockDevices(occupied_by, &discovery_error);
    if (!discovery_error.empty()) {
      reply->mutable_status()->set_code(1);
      reply->mutable_status()->set_message(discovery_error);
      return grpc::Status::OK;
    }
    for (const fs_browser::BlockDevice& device : devices) {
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
  });
}

}  // namespace daemon_rt
