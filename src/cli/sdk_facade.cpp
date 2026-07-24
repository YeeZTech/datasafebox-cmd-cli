#include "cli/sdk_facade.h"

#include <QDateTime>
#include <chrono>
#include <cstdlib>

#include <grpcpp/grpcpp.h>

#include "dvagent.grpc.pb.h"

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
  for (const auto& f : p.instance_apply_files()) {
    dscc::InstanceApplyFileInfo fi;
    fi.file_name = Q(f.file_name());
    fi.file_path = Q(f.file_path());
    fi.file_code = Q(f.file_code());
    fi.file_hash = Q(f.file_hash());
    fi.file_size = f.file_size();
    fi.is_master = f.is_master();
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
OpResult Unreachable(const grpc::Status& st) {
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
  req.set_user_id(S(session.user_id));
  req.set_user_name(S(session.user_name));
  req.set_display_name(S(session.display_name));
  req.set_access_token(S(session.access_token));
  req.set_refresh_token(S(session.refresh_token));
  req.set_server_url(S(session.server_url));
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

OpResult DsccBridge::CreateInstance(const dscc::InstanceInfo& info, const QString& whitelist_path,
                                    uint32_t whitelist_ttl_seconds, QString* instance_code_out) {
  dvagent::v1::CreateInstanceRequest req;
  auto* pi = req.mutable_info();
  pi->set_instance_name(S(info.instance_name));
  pi->set_domain_code(S(info.domain_code));
  pi->set_disk_partition(S(info.disk_partition));
  req.set_whitelist_path(S(whitelist_path));
  req.set_whitelist_ttl_seconds(whitelist_ttl_seconds);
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
                                            uint32_t ttl_seconds) {
  dvagent::v1::WhitelistRequest req;
  req.set_instance_code(S(instance_code));
  req.set_file_path(S(file_path));
  req.set_ttl_seconds(ttl_seconds);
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
// the final OpResult carried on the finished frame.
OpResult DriveProgress(grpc::ClientReader<dvagent::v1::Progress>* reader,
                       const DsccBridge::ProgressFn& progress) {
  dvagent::v1::Progress frame;
  OpResult result{false, QStringLiteral("传输未完成")};
  while (reader->Read(&frame)) {
    if (frame.finished()) {
      result = FromStatus(frame.status());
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

OpResult DsccBridge::ExportFileFromInstance(const QString& instance_code, const QString& file_path,
                                            uint32_t ttl_seconds) {
  dvagent::v1::ExportRequest req;
  req.set_instance_code(S(instance_code));
  req.set_file_path(S(file_path));
  req.set_ttl_seconds(ttl_seconds);
  grpc::ClientContext ctx;
  ctx.set_deadline(std::chrono::system_clock::now() + std::chrono::milliseconds(kOpTimeoutMs));
  auto reader = impl_->stub->ExportFile(&ctx, req);
  return DriveProgress(reader.get(), nullptr);
}

OpResult DsccBridge::EncryptFile(const QString& src_file, const QString& dst_file,
                                 const QString& public_key, const ProgressFn& progress) {
  dvagent::v1::EncryptFileRequest req;
  req.set_src_file(S(src_file));
  req.set_dst_file(S(dst_file));
  req.set_public_key(S(public_key));
  grpc::ClientContext ctx;
  ctx.set_deadline(std::chrono::system_clock::now() + std::chrono::milliseconds(kOpTimeoutMs));
  auto reader = impl_->stub->EncryptFile(&ctx, req);
  return DriveProgress(reader.get(), progress);
}

OpResult DsccBridge::ImportFileToInstance(const QString& instance_code, const QString& file_path,
                                          const ProgressFn& progress) {
  dvagent::v1::ImportRequest req;
  req.set_instance_code(S(instance_code));
  req.set_file_path(S(file_path));
  grpc::ClientContext ctx;
  ctx.set_deadline(std::chrono::system_clock::now() + std::chrono::milliseconds(kOpTimeoutMs));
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

// ---- display helpers (mirror of the former bridge helpers) ----
QString FormatTimestamp(uint64_t timestamp) {
  if (timestamp == 0) {
    return QStringLiteral("-");
  }
  const qint64 value = static_cast<qint64>(timestamp);
  const QDateTime time = timestamp > 100000000000ULL ? QDateTime::fromMSecsSinceEpoch(value)
                                                     : QDateTime::fromSecsSinceEpoch(value);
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

QString InstanceStatusText(uint32_t instance_status) {
  switch (instance_status) {
    case kInstanceStatusPending:
      return QStringLiteral("待审核");
    case kInstanceStatusApproved:
      return QStringLiteral("已授权");
    case kInstanceStatusRejected:
      return QStringLiteral("已拒绝");
    case kInstanceStatusRunning:
      return QStringLiteral("运行中");
    default:
      return QString::number(instance_status);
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
    default:
      return QString::number(status);
  }
}

QString PayerText(int pay_type) {
  switch (pay_type) {
    case 0:
      return QStringLiteral("无需支付");
    case 2:
      return QStringLiteral("使用者");
    default:
      return QStringLiteral("创建者");
  }
}

}  // namespace bridge
