#include "cli/sdk_facade.h"

#include <QDateTime>
#include <chrono>
#include <cstdlib>

#include <grpcpp/grpcpp.h>

#include "bridge/session_proto.h"
#include "dvagent.grpc.pb.h"
#include "telemetry/sentry_client.h"

namespace bridge {
namespace {

std::string ResolveSocketPath(const QString& explicit_path) {
  if (!explicit_path.isEmpty()) {
    return explicit_path.toStdString();
  }
  const char* env = std::getenv("DV_AGENT_SOCKET");
  if (env != nullptr && *env != '\0') {
    return env;
  }
  return "/run/dvagent/dvagent.sock";
}

}  // namespace

std::string DaemonSocketPath() { return ResolveSocketPath(QString()); }

namespace {

QString Q(const std::string& s) { return QString::fromStdString(s); }

std::string S(const QString& s) { return s.toStdString(); }

dscc::VisibleUserInfo FromProto(const dvagent::v1::VisibleUserInfo& p) {
  dscc::VisibleUserInfo o;
  o.account = Q(p.account());
  o.auth_user_id = Q(p.auth_user_id());
  o.auth_user_name = Q(p.auth_user_name());
  o.display_name = Q(p.display_name());
  return o;
}

dscc::DomainInfo FromProto(const dvagent::v1::DomainInfo& p) {
  dscc::DomainInfo o;
  o.domain_code = Q(p.domain_code());
  o.domain_name = Q(p.domain_name());
  o.domain_pub_key = Q(p.domain_pub_key());
  o.domain_pri_key = Q(p.domain_pri_key());
  o.remarks = Q(p.remarks());
  o.pay_type = p.pay_type();
  o.domain_type = p.domain_type();
  for (const auto& u : p.visible_users()) {
    o.visible_users.append(FromProto(u));
  }
  o.domain_status = p.domain_status();
  o.sync_status = p.sync_status();
  o.is_archived = p.is_archived();
  o.creator_user_id = Q(p.creator_user_id());
  o.creator_user_name = Q(p.creator_user_name());
  o.creator_display_name = Q(p.creator_display_name());
  o.created_at = p.created_at();
  o.updated_at = p.updated_at();
  o.can_manage = p.can_manage();
  o.creator_name = Q(p.creator_name());
  return o;
}

dscc::InstanceInfo FromProto(const dvagent::v1::InstanceInfo& p) {
  dscc::InstanceInfo o;
  o.instance_code = Q(p.instance_code());
  o.domain_code = Q(p.domain_code());
  o.instance_name = Q(p.instance_name());
  o.total_run_time = p.total_run_time();
  o.volumn_id = Q(p.volumn_id());
  o.volumn_size = p.volumn_size();
  o.disk_partition = Q(p.disk_partition());
  o.creator_user_id = Q(p.creator_user_id());
  o.instance_status = p.instance_status();
  o.sync_status = p.sync_status();
  o.created_at = p.created_at();
  o.domain_id = p.domain_id();
  o.expire_at = p.expire_at();
  o.mount_point = Q(p.mount_point());
  o.mounted = p.mounted();
  o.can_manage = p.can_manage();
  o.creator_name = Q(p.creator_name());
  o.locality = p.locality();
  o.storage_mode = static_cast<dscc::InstanceStorageMode>(p.storage_mode());
  o.directory_path = Q(p.directory_path());
  o.access_active = p.access_active();
  o.directory_available = p.directory_available();
  for (const auto& f : p.instance_apply_files()) {
    dscc::InstanceApplyFileInfo fi;
    fi.file_name = Q(f.file_name());
    fi.file_path = Q(f.file_path());
    fi.file_code = Q(f.file_code());
    fi.file_hash = Q(f.file_hash());
    fi.file_size = f.file_size();
    fi.is_master = f.is_master();
    for (const auto& argument : f.argv_whitelist().argv()) {
      fi.argv_spec.argv.push_back(Q(argument));
    }
    if (!fi.argv_spec.argv.isEmpty()) {
      fi.argv_spec.match_mode = static_cast<int>(f.argv_whitelist().match_mode());
      for (const auto index : f.argv_whitelist().arg_file_indexes()) {
        fi.argv_spec.arg_file_indexes.push_back(static_cast<int>(index));
      }
    }
    o.instance_apply_files.append(fi);
  }
  return o;
}

dscc::AuditInfo FromProto(const dvagent::v1::AuditInfo& p) {
  dscc::AuditInfo o;
  o.apply_code = Q(p.apply_code());
  o.applicant_user_id = Q(p.applicant_user_id());
  o.file_code = Q(p.file_code());
  o.file_name = Q(p.file_name());
  o.file_hash = Q(p.file_hash());
  o.file_size = p.file_size();
  o.status = p.status();
  o.created_at = p.created_at();
  o.instance_code = Q(p.instance_code());
  o.expire_at = p.expire_at();
  o.is_master = p.is_master();
  o.apply_reason = Q(p.apply_reason());
  o.reject_reason = Q(p.reject_reason());
  return o;
}

dscc::MessageInfo FromProto(const dvagent::v1::MessageInfo& p) {
  dscc::MessageInfo o;
  o.recipient = Q(p.recipient());
  o.message_code = Q(p.message_code());
  o.content = Q(p.content());
  o.type = p.type();
  o.time = p.time();
  o.read_status = p.read_status();
  o.created_at = p.created_at();
  return o;
}

OpResult FromStatus(const dvagent::v1::StatusReply& s) {
  OpResult r;
  r.ok = s.code() == 0;
  r.code = s.code();
  if (!r.ok) {
    r.error = Q(s.message());
  }
  return r;
}

// Maps an unreachable / failed RPC to an OpResult error so the command layer
// returns the general error exit code ("daemon unreachable" per the design).
//
// 文案对所有失败都一样（用户能做的事也确实只有去看 systemctl），但上报分两种：
// UNAVAILABLE/DEADLINE_EXCEEDED 是守护进程没起来或超时，用户自己能处理，不告警；
// INTERNAL/UNKNOWN/DATA_LOSS 说明 RPC 是在守护进程内部炸掉的——那一侧可能已经留下
// 崩溃事件，客户端这条标记让两边对得上，也覆盖守护进程没来得及上报就死掉的情况。
OpResult Unreachable(const grpc::Status& st) {
  switch (st.error_code()) {
    case grpc::StatusCode::INTERNAL:
    case grpc::StatusCode::UNKNOWN:
    case grpc::StatusCode::DATA_LOSS:
      telemetry::MarkInternalError();
      break;
    default:
      break;
  }
  return OpResult{false,
                  QStringLiteral("无法连接守护进程 dvagentd（%1）。请确认服务已启动："
                                 "systemctl status dvagent")
                      .arg(Q(st.error_message())),
                  1};
}

}  // namespace

struct DsccBridge::Impl {
  std::shared_ptr<grpc::Channel> channel;
  std::unique_ptr<dvagent::v1::DvAgent::Stub> stub;

  explicit Impl(const std::string& socket_path) {
    channel = grpc::CreateChannel("unix://" + socket_path, grpc::InsecureChannelCredentials());
    stub = dvagent::v1::DvAgent::NewStub(channel);
  }

  static std::unique_ptr<grpc::ClientContext> Context(int timeout_ms) {
    auto ctx = std::make_unique<grpc::ClientContext>();
    ctx->set_deadline(std::chrono::system_clock::now() + std::chrono::milliseconds(timeout_ms));
    return ctx;
  }
};

DsccBridge::DsccBridge(const QString& socket_path)
    : impl_(std::make_unique<Impl>(ResolveSocketPath(socket_path))) {}

DsccBridge::~DsccBridge() = default;

// ---- lifecycle: the daemon owns the real session/sync ----
bool DsccBridge::InitializeApp(QString*) { return true; }
bool DsccBridge::StartUserSession(const Session&, QString*) { return true; }
void DsccBridge::Shutdown() {}
bool DsccBridge::Ready() const {
  const auto session = session_store::Load();
  return session.has_value() && session->IsValid();
}
bool DsccBridge::SyncData(int) { return true; }

bool DsccBridge::Login(const Session& session, QString* error) {
  dvagent::v1::LoginRequest req;
  // 逐字段填充只写在 bridge::SessionToLoginRequest 一处，守护进程用对称的
  // SessionFromLoginRequest 还原：两边各抄一遍就会漏字段（owner 丢过一次）。
  SessionToLoginRequest(session, &req);
  dvagent::v1::LoginReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->Login(ctx.get(), req, &reply);
  if (!st.ok()) {
    if (error) *error = Unreachable(st).error;
    return false;
  }
  if (reply.status().code() != 0) {
    if (error) *error = Q(reply.status().message());
    return false;
  }
  return true;
}

bool DsccBridge::Logout(QString* error) {
  dvagent::v1::Empty req;
  dvagent::v1::StatusReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->Logout(ctx.get(), req, &reply);
  if (!st.ok()) {
    if (error) *error = Unreachable(st).error;
    return false;
  }
  return reply.code() == 0;
}

bool DsccBridge::Ping(QString* error) {
  dvagent::v1::Empty req;
  dvagent::v1::WhoAmIReply reply;
  // Short deadline: this is a liveness probe, so a dead daemon fails fast
  // instead of letting the command hang.
  auto ctx = Impl::Context(5000);
  const auto st = impl_->stub->WhoAmI(ctx.get(), req, &reply);
  if (!st.ok()) {  // transport failure = daemon unreachable
    if (error) *error = Unreachable(st).error;
    return false;
  }
  return true;  // any code (incl. not-logged-in) means the daemon answered
}

std::optional<DaemonIdentity> DsccBridge::WhoAmI(QString* error) const {
  dvagent::v1::Empty req;
  dvagent::v1::WhoAmIReply reply;
  auto ctx = Impl::Context(5000);
  const auto st = impl_->stub->WhoAmI(ctx.get(), req, &reply);
  if (!st.ok()) {  // transport failure = daemon unreachable
    if (error) *error = Unreachable(st).error;
    return std::nullopt;
  }
  // 守护进程可达但未登录时 user_id 为空——由调用方区分，不视为错误。
  DaemonIdentity identity;
  identity.user_id = Q(reply.user().user_id());
  identity.user_name = Q(reply.user().user_name());
  identity.display_name = Q(reply.user().display_name());
  identity.login_time = Q(reply.login_time());
  identity.env = Q(reply.env());
  identity.expired = reply.expired();
  return identity;
}

OpResult DsccBridge::EnsureSession() const {
  dvagent::v1::Empty req;
  dvagent::v1::StatusReply reply;
  // StartUserSession 内含 OpenBao 凭证解析（网络请求），给同步超时窗口。
  auto ctx = Impl::Context(kSyncTimeoutMs);
  const auto st = impl_->stub->EnsureSession(ctx.get(), req, &reply);
  if (!st.ok()) {
    return Unreachable(st);
  }
  return FromStatus(reply);
}

// ---- queries ----
QList<dscc::DomainInfo> DsccBridge::ListDomains(OpResult* status) const {
  dvagent::v1::ListDomainsRequest req;
  dvagent::v1::DomainListReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  QList<dscc::DomainInfo> out;
  const auto st = impl_->stub->ListDomains(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (st.ok()) {
    for (const auto& d : reply.domains()) {
      out.append(FromProto(d));
    }
  }
  return out;
}

std::optional<dscc::DomainInfo> DsccBridge::DetailDomain(const QString& domain_code) const {
  return FindDomainByIdentifier(domain_code);
}

std::optional<dscc::DomainInfo> DsccBridge::FindDomainByIdentifier(
    const QString& identifier) const {
  dvagent::v1::DomainRef req;
  req.set_identifier(S(identifier));
  dvagent::v1::DomainReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  const auto st = impl_->stub->GetDomain(ctx.get(), req, &reply);
  if (!st.ok() || reply.status().code() != 0) {
    return std::nullopt;
  }
  return FromProto(reply.domain());
}

QList<dscc::InstanceInfo> DsccBridge::ListInstances(const QString& domain_code,
                                                    OpResult* status) const {
  dvagent::v1::ListInstancesRequest req;
  req.set_domain_code(S(domain_code));
  dvagent::v1::InstanceListReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  QList<dscc::InstanceInfo> out;
  const auto st = impl_->stub->ListInstances(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (st.ok()) {
    for (const auto& i : reply.instances()) {
      if (!dvagent::v1::InstanceStorageMode_IsValid(i.storage_mode())) {
        if (status) *status = {false, QStringLiteral("未知实例存储模式"), 2};
        return {};
      }
      out.append(FromProto(i));
    }
  }
  return out;
}

std::optional<dscc::InstanceInfo> DsccBridge::DetailInstance(const QString& instance_code) const {
  dvagent::v1::InstanceRef req;
  req.set_instance_code(S(instance_code));
  dvagent::v1::InstanceReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  const auto st = impl_->stub->GetInstance(ctx.get(), req, &reply);
  if (!st.ok() || reply.status().code() != 0) {
    return std::nullopt;
  }
  if (!dvagent::v1::InstanceStorageMode_IsValid(reply.instance().storage_mode())) {
    return std::nullopt;
  }
  return FromProto(reply.instance());
}

QList<dscc::AuditInfo> DsccBridge::ListAudits(const QString& domain_code, uint32_t apply_type,
                                              OpResult* status) const {
  dvagent::v1::ListAuditsRequest req;
  req.set_domain_code(S(domain_code));
  req.set_apply_type(apply_type);
  dvagent::v1::AuditListReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  QList<dscc::AuditInfo> out;
  const auto st = impl_->stub->ListAudits(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (st.ok()) {
    for (const auto& a : reply.audits()) {
      out.append(FromProto(a));
    }
  }
  return out;
}

QList<dscc::MessageInfo> DsccBridge::ListMessages(OpResult* status) const {
  dvagent::v1::Empty req;
  dvagent::v1::MessageListReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  QList<dscc::MessageInfo> out;
  const auto st = impl_->stub->ListMessages(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (st.ok()) {
    for (const auto& m : reply.messages()) {
      out.append(FromProto(m));
    }
  }
  return out;
}

std::optional<dscc::VisibleUserInfo> DsccBridge::DetailVisibleUser(
    const QString& auth_user_id) const {
  dvagent::v1::UserRef req;
  req.set_auth_user_id(S(auth_user_id));
  dvagent::v1::VisibleUserReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  const auto st = impl_->stub->GetVisibleUser(ctx.get(), req, &reply);
  if (!st.ok() || reply.status().code() != 0) {
    return std::nullopt;
  }
  return FromProto(reply.user());
}

QStringList DsccBridge::ListDbTables(OpResult* status) const {
  dvagent::v1::Empty req;
  dvagent::v1::DbTableListReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  QStringList out;
  const auto st = impl_->stub->ListDbTables(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (st.ok() && reply.status().code() == 0) {
    for (const auto& table : reply.tables()) {
      out.append(Q(table));
    }
  }
  return out;
}

std::optional<DbTableContent> DsccBridge::ShowDbTable(const QString& table) const {
  dvagent::v1::DbTableRef req;
  req.set_table(S(table));
  dvagent::v1::DbTableReply reply;
  auto ctx = Impl::Context(kSyncTimeoutMs);
  const auto st = impl_->stub->ShowDbTable(ctx.get(), req, &reply);
  if (!st.ok() || reply.status().code() != 0) {
    return std::nullopt;
  }
  DbTableContent out;
  for (const auto& column : reply.columns()) {
    out.columns.append(Q(column));
  }
  for (const auto& row : reply.rows()) {
    QStringList values;
    for (const auto& value : row.values()) {
      values.append(Q(value));
    }
    out.rows.append(std::move(values));
  }
  return out;
}

// ---- operations ----
namespace {

template <typename Stub, typename Req, typename Reply, typename Call>
OpResult RunStatus(Stub* stub, const Req& req, Call call) {
  Reply reply;
  grpc::ClientContext ctx;
  ctx.set_deadline(std::chrono::system_clock::now() +
                   std::chrono::milliseconds(DsccBridge::kOpTimeoutMs));
  const grpc::Status st = call(stub, &ctx, req, &reply);
  if (!st.ok()) {
    return Unreachable(st);
  }
  return FromStatus(reply);
}

}  // namespace

OpResult DsccBridge::CreateDomain(const dscc::DomainInfo& info, QString* domain_code_out) {
  dvagent::v1::CreateDomainRequest req;
  req.set_domain_name(S(info.domain_name));
  req.set_remarks(S(info.remarks));
  req.set_pay_type(info.pay_type);
  for (const auto& u : info.visible_users) {
    auto* vu = req.add_visible_users();
    vu->set_account(S(u.account));
    vu->set_auth_user_id(S(u.auth_user_id));
    vu->set_auth_user_name(S(u.auth_user_name));
    vu->set_display_name(S(u.display_name));
  }
  dvagent::v1::DomainReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->CreateDomain(ctx.get(), req, &reply);
  if (!st.ok()) {
    return Unreachable(st);
  }
  if (domain_code_out != nullptr && reply.status().code() == 0) {
    *domain_code_out = Q(reply.domain().domain_code());
  }
  return FromStatus(reply.status());
}

OpResult DsccBridge::UpdateDomainDesc(const QString& domain_code, const QString& desc) {
  dvagent::v1::UpdateDomainRequest req;
  req.set_domain_code(S(domain_code));
  req.set_remarks(S(desc));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::UpdateDomainRequest,
                   dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->UpdateDomain(c, r, rep); });
}

OpResult DsccBridge::CloseDomain(const QString& domain_code) {
  dvagent::v1::DomainRef req;
  req.set_identifier(S(domain_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::DomainRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->CloseDomain(c, r, rep); });
}

OpResult DsccBridge::DeleteDomain(const QString& domain_code) {
  dvagent::v1::DomainRef req;
  req.set_identifier(S(domain_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::DomainRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->DeleteDomain(c, r, rep); });
}

OpResult DsccBridge::ArchiveDomain(const QString& domain_code) {
  dvagent::v1::DomainRef req;
  req.set_identifier(S(domain_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::DomainRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->ArchiveDomain(c, r, rep); });
}

OpResult DsccBridge::UnarchiveDomain(const QString& domain_code) {
  dvagent::v1::DomainRef req;
  req.set_identifier(S(domain_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::DomainRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->UnarchiveDomain(c, r, rep); });
}

OpResult DsccBridge::AddUserToDomain(const QString& domain_code, const QString& user_id) {
  dvagent::v1::DomainUserRequest req;
  req.set_domain_code(S(domain_code));
  req.set_user_id(S(user_id));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::DomainUserRequest,
                   dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->AddUserToDomain(c, r, rep); });
}

OpResult DsccBridge::RemoveUserFromDomain(const QString& domain_code, const QString& user_id) {
  dvagent::v1::DomainUserRequest req;
  req.set_domain_code(S(domain_code));
  req.set_user_id(S(user_id));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::DomainUserRequest,
                   dvagent::v1::StatusReply>(impl_->stub.get(), req,
                                             [](auto* s, auto* c, const auto& r, auto* rep) {
                                               return s->RemoveUserFromDomain(c, r, rep);
                                             });
}

OpResult DsccBridge::AuditRequest(const QString& audit_code, const QString& file_code,
                                  bool approved, const QString& reason) {
  dvagent::v1::AuditDecision req;
  req.set_audit_code(S(audit_code));
  req.set_file_code(S(file_code));
  req.set_approved(approved);
  req.set_reason(S(reason));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::AuditDecision,
                   dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->AuditRequest(c, r, rep); });
}

OpResult DsccBridge::AuditInstanceRequest(const QString& instance_code, bool approved) {
  dvagent::v1::AuditInstanceDecision req;
  req.set_instance_code(S(instance_code));
  req.set_approved(approved);
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::AuditInstanceDecision,
                   dvagent::v1::StatusReply>(impl_->stub.get(), req,
                                             [](auto* s, auto* c, const auto& r, auto* rep) {
                                               return s->AuditInstanceRequest(c, r, rep);
                                             });
}

OpResult DsccBridge::ReadMessage(const QString& message_code) {
  dvagent::v1::MessageRef req;
  req.set_message_code(S(message_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::MessageRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->ReadMessage(c, r, rep); });
}

OpResult DsccBridge::ReadAllMessages() {
  dvagent::v1::Empty req;
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::Empty, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->ReadAllMessages(c, r, rep); });
}

OpResult DsccBridge::DeleteMessage(const QString& message_code) {
  dvagent::v1::MessageRef req;
  req.set_message_code(S(message_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::MessageRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->DeleteMessage(c, r, rep); });
}

namespace {

// dscc::ArgvWhitelistSpec -> proto 表示；空 spec 不写入字段，对应按路径授权。
template <typename RequestT>
void FillArgvWhitelist(const dscc::ArgvWhitelistSpec& spec, RequestT* req) {
  if (spec.IsEmpty()) {
    return;
  }
  dvagent::v1::ArgvWhitelist* out = req->mutable_argv_whitelist();
  for (const QString& argument : spec.argv) {
    out->add_argv(S(argument));
  }
  out->set_match_mode(static_cast<uint32_t>(spec.match_mode));
  for (const int index : spec.arg_file_indexes) {
    out->add_arg_file_indexes(static_cast<uint32_t>(index));
  }
}

}  // namespace

OpResult DsccBridge::CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                                    qint64 expire_date_ms, QString* instance_code_out) {
  return CreateInstance(info, whitelist_path, expire_date_ms, dscc::ArgvWhitelistSpec(),
                        instance_code_out);
}

OpResult DsccBridge::CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                                    qint64 expire_date_ms, const dscc::ArgvWhitelistSpec& argv_spec,
                                    QString* instance_code_out) {
  if (info.storage_mode != dscc::InstanceStorageMode::kEncryptedDevice &&
      info.storage_mode != dscc::InstanceStorageMode::kDirectory) {
    return {false, QStringLiteral("未知实例存储模式"), 2};
  }
  const bool directory = info.storage_mode == dscc::InstanceStorageMode::kDirectory;
  if ((directory &&
       (info.directory_path.isEmpty() || !info.directory_path.startsWith(QLatin1Char('/')) ||
        info.directory_path == QStringLiteral("/") || info.directory_path.contains(QChar(0)) ||
        !info.disk_partition.isEmpty() || !info.volumn_id.isEmpty())) ||
      (!directory && (info.disk_partition.trimmed().isEmpty() || !info.directory_path.isEmpty()))) {
    return {false, QStringLiteral("必须且只能选择磁盘或目录存储"), 2};
  }
  dvagent::v1::CreateInstanceRequest req;
  auto* pi = req.mutable_info();
  pi->set_instance_name(S(info.instance_name));
  pi->set_domain_code(S(info.domain_code));
  pi->set_disk_partition(S(info.disk_partition));
  pi->set_storage_mode(static_cast<dvagent::v1::InstanceStorageMode>(info.storage_mode));
  pi->set_directory_path(S(info.directory_path));
  pi->set_volumn_id(S(info.volumn_id));
  pi->set_volumn_size(info.volumn_size);
  // Runtime ownership fields are deliberately not copied into creation requests.
  req.set_whitelist_path(S(whitelist_path));
  req.set_expire_date_ms(expire_date_ms);
  FillArgvWhitelist(argv_spec, &req);
  dvagent::v1::InstanceReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->CreateInstance(ctx.get(), req, &reply);
  if (!st.ok()) {
    return Unreachable(st);
  }
  if (instance_code_out != nullptr && reply.status().code() == 0) {
    *instance_code_out = Q(reply.instance().instance_code());
  }
  return FromStatus(reply.status());
}

OpResult DsccBridge::StartInstance(const QString& instance_code) {
  dvagent::v1::InstanceRef req;
  req.set_instance_code(S(instance_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::InstanceRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req, [](auto* s, auto* c, const auto& r, auto* rep) {
        dvagent::v1::InstanceReply ir;
        const auto st = s->StartInstance(c, r, &ir);
        *rep = ir.status();
        return st;
      });
}

OpResult DsccBridge::DeleteInstance(const QString& instance_code) {
  dvagent::v1::InstanceRef req;
  req.set_instance_code(S(instance_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::InstanceRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->DeleteInstance(c, r, rep); });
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
  dvagent::v1::WhitelistRequest req;
  req.set_instance_code(S(instance_code));
  req.set_file_path(S(file_path));
  req.set_expire_date_ms(expire_date_ms);
  req.set_apply_reason(S(apply_reason.trimmed()));
  FillArgvWhitelist(argv_spec, &req);
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::WhitelistRequest,
                   dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->AddWhitelist(c, r, rep); });
}

OpResult DsccBridge::RemoveWhitelistFromInstance(const QString& instance_code,
                                                 const QString& file_code) {
  dvagent::v1::WhitelistRef req;
  req.set_instance_code(S(instance_code));
  req.set_file_code(S(file_code));
  return RunStatus<dvagent::v1::DvAgent::Stub, dvagent::v1::WhitelistRef, dvagent::v1::StatusReply>(
      impl_->stub.get(), req,
      [](auto* s, auto* c, const auto& r, auto* rep) { return s->RemoveWhitelist(c, r, rep); });
}

namespace {

// Reads a server-streaming Progress and drives the progress callback; returns
// the final OpResult carried on the finished frame. When result_path is given,
// it receives the收尾帧 result_path（守护进程实际落盘的目标路径，见 EncryptFile）。
OpResult DriveProgress(grpc::ClientReader<dvagent::v1::Progress>* reader,
                       const DsccBridge::ProgressFn& progress, QString* result_path = nullptr) {
  dvagent::v1::Progress frame;
  OpResult result{false, QStringLiteral("传输未完成")};
  while (reader->Read(&frame)) {
    if (frame.finished()) {
      result = FromStatus(frame.status());
      if (result_path != nullptr) {
        *result_path = Q(frame.result_path());
      }
    } else if (progress) {
      progress(frame.processed_bytes(), frame.total_bytes());
    }
  }
  const grpc::Status st = reader->Finish();
  if (!st.ok()) {
    return Unreachable(st);
  }
  return result;
}

}  // namespace

// 流式文件操作（导出/加密/导入）**不设 deadline**。
//
// 这三个操作的耗时由文件大小决定，几个 GB 走完远超 kOpTimeoutMs(120s)；一旦超时，
// gRPC 在流中途抛 DEADLINE_EXCEEDED，而守护进程侧的加密/导入**已经在写目标文件**，
// 客户端只会看到"传输未完成"，磁盘上却留着半截产物。用一个固定时限去裁决一个时长
// 本就无上界的操作，除了制造这种半成品没有别的效果。
//
// 活性由别处保证：进度帧持续到达即说明对端在干活；对端进程死掉时流会直接断开，
// DriveProgress 的 reader->Finish() 立刻返回错误，不需要靠超时兜底。
OpResult DsccBridge::ExportFileFromInstance(const QString& instance_code, const QString& file_path,
                                            const QString& apply_reason) {
  dvagent::v1::ExportRequest req;
  req.set_instance_code(S(instance_code));
  req.set_file_path(S(file_path));
  req.set_apply_reason(S(apply_reason));
  grpc::ClientContext ctx;
  auto reader = impl_->stub->ExportFile(&ctx, req);
  return DriveProgress(reader.get(), nullptr);
}

OpResult DsccBridge::EncryptFile(const QString& src_file, const QString& dst_file,
                                 const QString& public_key, const QString& domain_code,
                                 const ProgressFn& progress, QString* result_path) {
  dvagent::v1::EncryptFileRequest req;
  req.set_src_file(S(src_file));
  req.set_dst_file(S(dst_file));
  req.set_public_key(S(public_key));
  req.set_domain_code(S(domain_code));
  grpc::ClientContext ctx;
  auto reader = impl_->stub->EncryptFile(&ctx, req);
  return DriveProgress(reader.get(), progress, result_path);
}

OpResult DsccBridge::ImportFileToInstance(const QString& instance_code, const QString& file_path,
                                          const ProgressFn& progress) {
  dvagent::v1::ImportRequest req;
  req.set_instance_code(S(instance_code));
  req.set_file_path(S(file_path));
  grpc::ClientContext ctx;
  auto reader = impl_->stub->ImportFile(&ctx, req);
  return DriveProgress(reader.get(), progress);
}

// ---- realtime streams ----
bool DsccBridge::StreamEvents(int domain_filter,
                              const std::function<bool(const EventInfo&)>& on_event,
                              QString* error) {
  dvagent::v1::StreamEventsRequest req;
  req.set_domain_id(domain_filter);
  grpc::ClientContext ctx;
  auto reader = impl_->stub->StreamEvents(&ctx, req);
  dvagent::v1::Event ev;
  while (reader->Read(&ev)) {
    EventInfo info;
    info.type = static_cast<int>(ev.type());
    info.pid = ev.pid();
    info.tgid = ev.tgid();
    info.domain_id = ev.domain_id();
    info.is_read = ev.is_read();
    info.timestamp = ev.timestamp();
    info.exec_path = Q(ev.exec_path());
    info.file_path = Q(ev.file_path());
    info.heartbeat = ev.heartbeat();
    if (!on_event(info)) {
      ctx.TryCancel();
      break;
    }
  }
  const grpc::Status st = reader->Finish();
  if (!st.ok() && st.error_code() != grpc::StatusCode::CANCELLED) {
    if (error) *error = Unreachable(st).error;
    return false;
  }
  return true;
}

bool DsccBridge::StreamInstanceStatus(
    const QString& instance_code, const std::function<bool(const InstanceStatusInfo&)>& on_status,
    QString* error) {
  dvagent::v1::InstanceRef req;
  req.set_instance_code(S(instance_code));
  grpc::ClientContext ctx;
  auto reader = impl_->stub->StreamInstanceStatus(&ctx, req);
  dvagent::v1::InstanceStatus st_msg;
  while (reader->Read(&st_msg)) {
    InstanceStatusInfo info;
    info.instance_code = Q(st_msg.instance_code());
    info.domain_id = st_msg.domain_id();
    info.mount_point = Q(st_msg.mount_point());
    info.state = static_cast<int>(st_msg.state());
    info.last_event_ts = st_msg.last_event_ts();
    info.heartbeat = st_msg.heartbeat();
    if (!on_status(info)) {
      ctx.TryCancel();
      break;
    }
  }
  const grpc::Status st = reader->Finish();
  if (!st.ok() && st.error_code() != grpc::StatusCode::CANCELLED) {
    if (error) *error = Unreachable(st).error;
    return false;
  }
  return true;
}

bool DsccBridge::StreamDataChanges(const std::function<bool(const DataChangeInfo&)>& on_change,
                                   QString* error) {
  dvagent::v1::Empty req;
  grpc::ClientContext ctx;
  auto reader = impl_->stub->StreamDataChanges(&ctx, req);
  dvagent::v1::DataChangeEvent ev;
  while (reader->Read(&ev)) {
    DataChangeInfo info;
    info.kind = Q(ev.kind());
    info.event_type = Q(ev.event_type());
    info.message_code = Q(ev.message_code());
    info.message = Q(ev.message());
    info.heartbeat = ev.heartbeat();
    if (!on_change(info)) {
      ctx.TryCancel();
      break;
    }
  }
  const grpc::Status st = reader->Finish();
  if (!st.ok() && st.error_code() != grpc::StatusCode::CANCELLED) {
    if (error) *error = Unreachable(st).error;
    return false;
  }
  return true;
}

// ---- 点对点文件传输 ----
OpResult DsccBridge::StartTransfer(const QString& file_path, const QString& domain_code,
                                   QString* transfer_id) {
  dvagent::v1::SendFileRequest req;
  req.set_file_path(S(file_path));
  req.set_domain_code(S(domain_code));
  dvagent::v1::StartTransferReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->StartTransfer(ctx.get(), req, &reply);
  if (!st.ok()) {
    return Unreachable(st);
  }
  if (transfer_id != nullptr) {
    *transfer_id = Q(reply.transfer_id());
  }
  return FromStatus(reply.status());
}

OpResult DsccBridge::StartReceive(const QString& room_code, const QString& output_dir,
                                  QString* transfer_id) {
  dvagent::v1::RecvFileRequest req;
  req.set_room_code(S(room_code));
  req.set_output_dir(S(output_dir));
  dvagent::v1::StartTransferReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->StartReceive(ctx.get(), req, &reply);
  if (!st.ok()) {
    return Unreachable(st);
  }
  if (transfer_id != nullptr) {
    *transfer_id = Q(reply.transfer_id());
  }
  return FromStatus(reply.status());
}

OpResult DsccBridge::WatchTransfer(const QString& transfer_id, const TransferFn& on_update,
                                   QString* result_path) {
  dvagent::v1::TransferRef req;
  req.set_transfer_id(S(transfer_id));
  // 不设 deadline：等对方输入取件码本就可能花上几分钟（信令服务侧房间有效期 1 小时）。
  grpc::ClientContext ctx;
  auto reader = impl_->stub->WatchTransfer(&ctx, req);

  dvagent::v1::TransferProgress frame;
  OpResult result{false, QStringLiteral("传输未完成")};
  bool detached = false;
  while (reader->Read(&frame)) {
    // 落盘路径在终态那一帧才定稿（同名文件会被追加 " (1)"），但每帧都回填：
    // 中途重连的订阅者不必等下一次终态。
    if (result_path != nullptr && !frame.file_path().empty()) {
      *result_path = Q(frame.file_path());
    }
    if (frame.finished()) {
      result = FromStatus(frame.status());
      continue;
    }
    if (!on_update) {
      continue;
    }
    TransferUpdate update;
    update.stage = static_cast<int>(frame.stage());
    update.direction = frame.direction();
    update.room_code = Q(frame.room_code());
    update.file_name = Q(frame.file_name());
    update.processed = frame.processed_bytes();
    update.total = frame.total_bytes();
    update.file_path = Q(frame.file_path());
    if (!on_update(update)) {
      // 只是不看了，传输继续跑——中止要显式调 CancelTransfer。
      detached = true;
      ctx.TryCancel();
      break;
    }
  }
  const grpc::Status st = reader->Finish();
  if (detached) {
    return OpResult{true, QString(), 0};
  }
  if (!st.ok()) {
    return Unreachable(st);
  }
  return result;
}

OpResult DsccBridge::CancelTransfer(const QString& transfer_id) {
  dvagent::v1::TransferRef req;
  req.set_transfer_id(S(transfer_id));
  dvagent::v1::StatusReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->CancelTransfer(ctx.get(), req, &reply);
  return st.ok() ? FromStatus(reply) : Unreachable(st);
}

QList<ActiveTransferInfo> DsccBridge::ListActiveTransfers(OpResult* status) const {
  dvagent::v1::Empty req;
  dvagent::v1::ActiveTransferListReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  QList<ActiveTransferInfo> out;
  const auto st = impl_->stub->ListActiveTransfers(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (!st.ok()) {
    return out;
  }
  for (const auto& t : reply.transfers()) {
    ActiveTransferInfo info;
    info.transfer_id = Q(t.transfer_id());
    info.direction = t.direction();
    info.file_path = Q(t.file_path());
    info.file_name = Q(t.file_name());
    info.room_code = Q(t.room_code());
    info.domain_code = Q(t.domain_code());
    info.output_dir = Q(t.output_dir());
    info.stage = static_cast<int>(t.stage());
    info.processed = t.processed_bytes();
    info.total = t.total_bytes();
    info.started_at = t.started_at();
    out.append(info);
  }
  return out;
}

// ---- 本地操作记录 ----
QList<EncryptRecordInfo> DsccBridge::ListEncryptRecords(const QString& domain_code, int limit,
                                                        OpResult* status) const {
  dvagent::v1::ListEncryptRecordsRequest req;
  req.set_domain_code(S(domain_code));
  req.set_limit(limit);
  dvagent::v1::EncryptRecordListReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  QList<EncryptRecordInfo> out;
  const auto st = impl_->stub->ListEncryptRecords(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (!st.ok()) {
    return out;
  }
  for (const auto& r : reply.records()) {
    EncryptRecordInfo info;
    info.id = r.id();
    info.domain_code = Q(r.domain_code());
    info.src_path = Q(r.src_path());
    info.dst_path = Q(r.dst_path());
    info.size = r.size();
    info.created_at = r.created_at();
    info.ok = r.ok();
    info.error = Q(r.error());
    out.append(info);
  }
  return out;
}

QList<TransferRecordInfo> DsccBridge::ListTransferRecords(int limit, OpResult* status) const {
  dvagent::v1::ListTransferRecordsRequest req;
  req.set_limit(limit);
  dvagent::v1::TransferRecordListReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  QList<TransferRecordInfo> out;
  const auto st = impl_->stub->ListTransferRecords(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (!st.ok()) {
    return out;
  }
  for (const auto& r : reply.records()) {
    TransferRecordInfo info;
    info.id = r.id();
    info.transfer_id = Q(r.transfer_id());
    info.direction = r.direction();
    info.file_path = Q(r.file_path());
    info.file_name = Q(r.file_name());
    info.size = r.size();
    info.bytes = r.bytes();
    info.room_code = Q(r.room_code());
    info.domain_code = Q(r.domain_code());
    info.instance_code = Q(r.instance_code());
    info.started_at = r.started_at();
    info.finished_at = r.finished_at();
    info.status = r.status();
    info.error = Q(r.error());
    out.append(info);
  }
  return out;
}

OpResult DsccBridge::DeleteTransferRecord(qint64 id) {
  dvagent::v1::TransferRecordRef req;
  req.set_id(id);
  dvagent::v1::StatusReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->DeleteTransferRecord(ctx.get(), req, &reply);
  return st.ok() ? FromStatus(reply) : Unreachable(st);
}

OpResult DsccBridge::RecordTransfer(const QString& file_path, const QString& file_name,
                                    quint64 size, const QString& room_code,
                                    const QString& instance_code, bool ok, const QString& error) {
  dvagent::v1::RecordTransferRequest req;
  req.set_file_path(S(file_path));
  req.set_file_name(S(file_name));
  req.set_size(size);
  req.set_room_code(S(room_code));
  req.set_instance_code(S(instance_code));
  req.set_ok(ok);
  req.set_error(S(error));
  dvagent::v1::StatusReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->RecordTransfer(ctx.get(), req, &reply);
  return st.ok() ? FromStatus(reply) : Unreachable(st);
}

// ---- 服务端文件浏览 ----
std::optional<DirListing> DsccBridge::ListDirectory(const QString& path, bool show_hidden,
                                                    bool dirs_only, const QString& name_filter,
                                                    OpResult* status) const {
  dvagent::v1::ListDirectoryRequest req;
  req.set_path(S(path));
  req.set_show_hidden(show_hidden);
  req.set_dirs_only(dirs_only);
  req.set_name_filter(S(name_filter));
  dvagent::v1::ListDirectoryReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->ListDirectory(ctx.get(), req, &reply);
  const OpResult op = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  if (status) {
    *status = op;
  }
  if (!op.ok) {
    return std::nullopt;
  }
  DirListing listing;
  listing.path = Q(reply.path());
  listing.parent = Q(reply.parent());
  listing.truncated = reply.truncated();
  for (const auto& e : reply.entries()) {
    DirEntryInfo entry;
    entry.name = Q(e.name());
    entry.path = Q(e.path());
    entry.is_dir = e.is_dir();
    entry.is_symlink = e.is_symlink();
    entry.size = e.size();
    entry.modified_at = e.modified_at();
    entry.readable = e.readable();
    listing.entries.append(entry);
  }
  return listing;
}

std::optional<DsccBridge::PathResolution> DsccBridge::ResolvePath(const QString& path,
                                                                  OpResult* status) const {
  dvagent::v1::ResolvePathRequest req;
  req.set_path(path.toStdString());
  dvagent::v1::ResolvePathReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->ResolvePath(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (!st.ok() || reply.status().code() != 0) {
    return std::nullopt;
  }
  PathResolution out;
  out.canonical_path = Q(reply.canonical_path());
  out.instance_code = Q(reply.instance_code());
  out.mount_point = Q(reply.mount_point());
  out.mounted = reply.mounted();
  out.is_mount_root = reply.is_mount_root();
  return out;
}

std::optional<DsccBridge::ArgvWhitelistResolution> DsccBridge::ResolveArgvWhitelist(
    const ArgvWhitelistResolveInput& input, OpResult* status) const {
  dvagent::v1::ResolveArgvWhitelistRequest req;
  for (const std::string& arg : input.argv) {
    req.add_argv(arg);
  }
  req.set_allow_extra_args(input.allow_extra_args);
  for (const int index : input.file_indexes) {
    req.add_arg_file_indexes(index);
  }
  for (const int index : input.no_file_indexes) {
    req.add_no_arg_file_indexes(index);
  }
  req.set_exec_path_override(input.exec_path_override);

  dvagent::v1::ResolveArgvWhitelistReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  const auto st = impl_->stub->ResolveArgvWhitelist(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (!st.ok() || reply.status().code() != 0) {
    return std::nullopt;
  }

  ArgvWhitelistResolution out;
  out.exec_path = reply.exec_path();
  for (const auto& arg : reply.argv_whitelist().argv()) {
    out.spec.argv.push_back(Q(arg));
  }
  if (!out.spec.argv.isEmpty()) {
    out.spec.match_mode = static_cast<int>(reply.argv_whitelist().match_mode());
    for (const uint32_t index : reply.argv_whitelist().arg_file_indexes()) {
      out.spec.arg_file_indexes.push_back(static_cast<int>(index));
    }
  }
  for (const uint32_t index : reply.auto_detected_file_indexes()) {
    out.auto_detected_file_indexes.push_back(static_cast<int>(index));
  }
  for (const uint32_t index : reply.relative_path_indexes()) {
    out.relative_path_indexes.push_back(static_cast<int>(index));
  }
  return out;
}

QList<BlockDeviceInfo> DsccBridge::ListBlockDevices(OpResult* status) const {
  dvagent::v1::Empty req;
  dvagent::v1::BlockDeviceListReply reply;
  auto ctx = Impl::Context(kOpTimeoutMs);
  QList<BlockDeviceInfo> out;
  const auto st = impl_->stub->ListBlockDevices(ctx.get(), req, &reply);
  if (status) {
    *status = st.ok() ? FromStatus(reply.status()) : Unreachable(st);
  }
  if (!st.ok()) {
    return out;
  }
  for (const auto& d : reply.devices()) {
    BlockDeviceInfo device;
    device.path = Q(d.path());
    device.name = Q(d.name());
    device.size_bytes = d.size_bytes();
    device.fs_type = Q(d.fs_type());
    device.label = Q(d.label());
    device.model = Q(d.model());
    device.mount_point = Q(d.mount_point());
    device.removable = d.removable();
    device.eligible = d.eligible();
    device.ineligible_reason = Q(d.ineligible_reason());
    out.append(device);
  }
  return out;
}

// ---- display helpers (mirror of the former bridge helpers) ----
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

bool IsInstanceLocallyAvailable(const dscc::InstanceInfo& info) {
  if (info.storage_mode == dscc::InstanceStorageMode::kDirectory) {
    return info.locality == kInstanceLocalityAvailable && info.directory_available &&
           !info.directory_path.isEmpty() && info.disk_partition.isEmpty() &&
           info.volumn_id.isEmpty();
  }
  return info.storage_mode == dscc::InstanceStorageMode::kEncryptedDevice &&
         info.locality == kInstanceLocalityAvailable;
}

QString InstanceLocalityReasonText(const dscc::InstanceInfo& info) {
  if (info.storage_mode == dscc::InstanceStorageMode::kDirectory) {
    if (info.locality == kInstanceLocalityNotOnThisMachine)
      return QStringLiteral("该目录实例在本机没有本地绑定，请到创建它的机器上操作");
    if (info.locality == kInstanceLocalityDeviceMissing)
      return QStringLiteral("配置目录或其原有挂载当前不可用，请恢复原目录/挂载后重试");
    return QString();
  }
  switch (info.locality) {
    case kInstanceLocalityNotOnThisMachine:
      // 从别的机器同步过来的记录：本机压根没有这块盘的绑定信息。
      return QStringLiteral("该实例的数据盘不在本机，请到持有该数据盘的机器上操作");
    case kInstanceLocalityDeviceMissing:
      return QStringLiteral("该实例的数据盘当前未连接，请接好磁盘后重试");
    default:
      return QString();
  }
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
      // 后端再扩状态码时，宁可显示一句看得懂的兜底，也不要把裸数字甩到状态列里
      // ——"5"/"6" 就是这么漏出去过的。与桌面端 DomainUtils.normalizeInstanceStatus 一致。
      return QStringLiteral("未知状态(%1)").arg(info.instance_status);
  }
}

std::optional<dscc::InstanceInfo> FindCreateFailedConflict(
    const QList<dscc::InstanceInfo>& instances, const QString& instance_name,
    const QString& disk_partition) {
  const QString name = instance_name.trimmed();
  const QString disk = disk_partition.trimmed();
  for (const dscc::InstanceInfo& info : instances) {
    if (!IsInstanceCreateFailed(info)) {
      continue;
    }
    if (!name.isEmpty() && info.instance_name.trimmed() == name) {
      return info;
    }
    if (!disk.isEmpty() && info.disk_partition.trimmed() == disk) {
      return info;
    }
  }
  return std::nullopt;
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
      return QStringLiteral("未知状态(%1)").arg(status);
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

}  // namespace bridge
