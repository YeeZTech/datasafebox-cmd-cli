// Regression contracts for R4-DEF-02:
// - Export apply reason forwarding (CLI --reason & Web POST /api/instances/:id/export)
// - Web GET /api/audits exposing fileHash, applyReason, rejectReason
// - CLI dv audit export-detail & whitelist-detail (table + --format json)
#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <httplib.h>

#include "bridge/backend_client.h"
#include "bridge/casdoor_client.h"
#include "cli/command.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/instance/actions.h"
#include "cli/sdk_facade.h"
#include "dvagent.grpc.pb.h"
#include "web/api_routes.h"
#include "web/web_session.h"

#define CHECK(condition)                                                \
  do {                                                                  \
    if (!(condition)) {                                                 \
      std::cerr << "failed at " << __LINE__ << ": " #condition << '\n'; \
      return 1;                                                         \
    }                                                                   \
  } while (false)

namespace {
namespace wire = dvagent::v1;

class MockAgent final : public wire::DvAgent::Service {
 public:
  std::mutex mutex;
  wire::InstanceInfo instance;
  std::vector<wire::AuditInfo> whitelist_audits;
  std::vector<wire::AuditInfo> export_audits;
  std::vector<wire::ExportRequest> export_requests;
  std::vector<std::string> created_domain_names;

  grpc::Status WhoAmI(grpc::ServerContext*, const wire::Empty*, wire::WhoAmIReply* out) override {
    out->mutable_user()->set_user_id("user");
    return grpc::Status::OK;
  }

  grpc::Status EnsureSession(grpc::ServerContext*, const wire::Empty*,
                             wire::StatusReply*) override {
    return grpc::Status::OK;
  }

  grpc::Status ListDomains(grpc::ServerContext*, const wire::ListDomainsRequest*,
                           wire::DomainListReply* out) override {
    auto* d = out->add_domains();
    d->set_domain_code("DOM1");
    d->set_domain_name("DemoDomain");
    d->set_domain_status(1);
    d->set_creator_user_id("user");
    d->set_can_manage(true);
    return grpc::Status::OK;
  }

  grpc::Status CreateDomain(grpc::ServerContext*, const wire::CreateDomainRequest* req,
                            wire::DomainReply* out) override {
    {
      std::lock_guard<std::mutex> lock(mutex);
      created_domain_names.push_back(req->domain_name());
    }
    out->mutable_status()->set_code(0);
    auto* d = out->mutable_domain();
    d->set_domain_code("DOM_DUP_1");
    d->set_domain_name(req->domain_name());
    d->set_domain_status(1);
    d->set_creator_user_id("user");
    d->set_can_manage(true);
    return grpc::Status::OK;
  }

  grpc::Status GetDomain(grpc::ServerContext*, const wire::DomainRef*,
                         wire::DomainReply* out) override {
    auto* d = out->mutable_domain();
    d->set_domain_code("DOM1");
    d->set_domain_name("DemoDomain");
    d->set_domain_status(1);
    d->set_creator_user_id("user");
    d->set_can_manage(true);
    return grpc::Status::OK;
  }

  grpc::Status ListInstances(grpc::ServerContext*, const wire::ListInstancesRequest*,
                             wire::InstanceListReply* out) override {
    std::lock_guard<std::mutex> lock(mutex);
    *out->add_instances() = instance;
    return grpc::Status::OK;
  }

  grpc::Status GetInstance(grpc::ServerContext*, const wire::InstanceRef*,
                           wire::InstanceReply* out) override {
    std::lock_guard<std::mutex> lock(mutex);
    *out->mutable_instance() = instance;
    return grpc::Status::OK;
  }

  grpc::Status ListAudits(grpc::ServerContext*, const wire::ListAuditsRequest* req,
                          wire::AuditListReply* out) override {
    std::lock_guard<std::mutex> lock(mutex);
    const auto& src = req->apply_type() == 2 ? export_audits : whitelist_audits;
    for (const auto& a : src) {
      *out->add_audits() = a;
    }
    return grpc::Status::OK;
  }

  grpc::Status ExportFile(grpc::ServerContext*, const wire::ExportRequest* req,
                          grpc::ServerWriter<wire::Progress>* writer) override {
    {
      std::lock_guard<std::mutex> lock(mutex);
      export_requests.push_back(*req);
    }
    wire::Progress p;
    p.set_finished(true);
    p.mutable_status()->set_code(0);
    writer->Write(p);
    return grpc::Status::OK;
  }
};

struct HttpFixture {
  httplib::Server server;
  std::thread worker;
  ~HttpFixture() {
    server.stop();
    if (worker.joinable()) worker.join();
  }
};

std::string RunAndCaptureStdout(cli_support::Command* cmd, const cli_support::AppContext& ctx,
                                const CommandOptions& opts, int* rc_out) {
  std::ostringstream capture;
  std::streambuf* prev = std::cout.rdbuf(capture.rdbuf());
  const int rc = cmd->Run(ctx, opts);
  std::cout.rdbuf(prev);
  if (rc_out != nullptr) *rc_out = rc;
  return capture.str();
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);

  QTemporaryDir temp;
  CHECK(temp.isValid());
  qputenv("DV_DATA_DIR", temp.path().toUtf8());
  const std::string socket = (temp.path() + "/agent.sock").toStdString();
  qputenv("DV_AGENT_SOCKET", socket.c_str());

  MockAgent agent;
  agent.instance.set_instance_code("INST1");
  agent.instance.set_domain_code("DOM1");
  agent.instance.set_instance_name("InstOne");
  agent.instance.set_instance_status(3);  // running
  agent.instance.set_creator_user_id("user");
  agent.instance.set_can_manage(true);
  agent.instance.set_mounted(true);
  agent.instance.set_mount_point("/mnt/INST1");
  agent.instance.set_locality(bridge::kInstanceLocalityAvailable);

  const std::string kExportHash =
      "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  {
    wire::AuditInfo exp;
    exp.set_apply_code("APPLY_EXP_1");
    exp.set_applicant_user_id("user");
    exp.set_file_code("FILE_EXP_1");
    exp.set_file_name("report.csv");
    exp.set_file_hash(kExportHash);
    exp.set_file_size(1024);
    exp.set_status(2);  // rejected
    exp.set_created_at(1700000000000ULL);
    exp.set_instance_code("INST1");
    exp.set_is_master(true);
    exp.set_apply_reason("季度审计报告导出");
    exp.set_reject_reason("包含敏感身份证号");
    agent.export_audits.push_back(exp);
  }
  {
    wire::AuditInfo wl;
    wl.set_apply_code("APPLY_WL_1");
    wl.set_applicant_user_id("user");
    wl.set_file_code("FILE_WL_1");
    wl.set_file_name("/usr/bin/cat");
    wl.set_file_hash("fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210");
    wl.set_file_size(4096);
    wl.set_status(2);  // rejected
    wl.set_created_at(1700000000000ULL);
    wl.set_instance_code("INST1");
    wl.set_is_master(true);
    wl.set_apply_reason("排查线上日志需要");
    wl.set_reject_reason("请缩小为细粒度命令行白名单");
    agent.whitelist_audits.push_back(wl);
  }

  grpc::ServerBuilder grpc_builder;
  grpc_builder.AddListeningPort("unix://" + socket, grpc::InsecureServerCredentials());
  grpc_builder.RegisterService(&agent);
  auto grpc_server = grpc_builder.BuildAndStart();
  CHECK(grpc_server != nullptr);

  bridge::Session session;
  session.user_id = "user";
  session.user_name = "user";
  session.owner = "test";
  session.access_token = "mock-token";
  CHECK(bridge::session_store::Save(session));

  bridge::DsccBridge bridge(QString::fromStdString(socket));
  bridge::BackendClient backend(QString{});
  bridge::CasdoorClient casdoor(QString{});
  const cli_support::AppContext ctx{bridge, backend, casdoor};

  HttpFixture http;
  web::RegisterApiRoutes(&http.server, ctx);
  const int port = http.server.bind_to_any_port("127.0.0.1");
  CHECK(port > 0);
  http.worker = std::thread([&]() { http.server.listen_after_bind(); });
  httplib::Client client("127.0.0.1", port);
  client.set_connection_timeout(5);

  QString auth_error;
  CHECK(web::SessionSigner::Init(&auth_error));
  const httplib::Headers auth_headers{
      {"Cookie",
       std::string(web::SessionSigner::kCookieName) + "=" +
           web::SessionSigner::Issue(QStringLiteral("user"), QStringLiteral("fixture"), 3600)}};

  // 1. Web GET /api/audits?type=export returns fileHash, applyReason, rejectReason
  {
    auto res = client.Get("/api/audits?type=export&domain=DOM1", auth_headers);
    CHECK(res && res->status == 200);
    const QJsonObject root = QJsonDocument::fromJson(QByteArray::fromStdString(res->body)).object();
    const QJsonArray audits = root.value("audits").toArray();
    CHECK(audits.size() == 1);
    const QJsonObject a = audits[0].toObject();
    CHECK(a.value("fileHash").toString().toStdString() == kExportHash);
    CHECK(a.value("applyReason").toString() == QStringLiteral("季度审计报告导出"));
    CHECK(a.value("rejectReason").toString() == QStringLiteral("包含敏感身份证号"));
  }

  // 2. Web GET /api/audits?type=whitelist returns applyReason, rejectReason
  {
    auto res = client.Get("/api/audits?type=whitelist&domain=DOM1", auth_headers);
    CHECK(res && res->status == 200);
    const QJsonObject root = QJsonDocument::fromJson(QByteArray::fromStdString(res->body)).object();
    const QJsonArray audits = root.value("audits").toArray();
    CHECK(audits.size() == 1);
    const QJsonObject a = audits[0].toObject();
    CHECK(a.value("applyReason").toString() == QStringLiteral("排查线上日志需要"));
    CHECK(a.value("rejectReason").toString() == QStringLiteral("请缩小为细粒度命令行白名单"));
  }

  // 3. Web POST /api/instances/INST1/export validates and forwards reason
  {
    const std::string over_long(501, 'a');
    QJsonObject bad_body;
    bad_body.insert("path", "/mnt/INST1/report.csv");
    bad_body.insert("reason", QString::fromStdString(over_long));
    auto bad_res = client.Post("/api/instances/INST1/export", auth_headers,
                               QJsonDocument(bad_body).toJson(QJsonDocument::Compact).toStdString(),
                               "application/json");
    CHECK(bad_res && bad_res->status == 400);

    QJsonObject bad_type;
    bad_type.insert("path", "/mnt/INST1/report.csv");
    bad_type.insert("reason", 123);
    auto bad_type_res = client.Post(
        "/api/instances/INST1/export", auth_headers,
        QJsonDocument(bad_type).toJson(QJsonDocument::Compact).toStdString(), "application/json");
    CHECK(bad_type_res && bad_type_res->status == 400);

    QJsonObject ok_body;
    ok_body.insert("path", "/mnt/INST1/report.csv");
    ok_body.insert("reason", QStringLiteral("Web提交导出原因"));
    auto ok_res = client.Post("/api/instances/INST1/export", auth_headers,
                              QJsonDocument(ok_body).toJson(QJsonDocument::Compact).toStdString(),
                              "application/json");
    CHECK(ok_res && ok_res->status == 200);
    std::lock_guard<std::mutex> lock(agent.mutex);
    CHECK(agent.export_requests.size() == 1);
    CHECK(agent.export_requests.back().apply_reason() == "Web提交导出原因");
  }

  // 4. CLI dv instance export forwards --reason
  {
    auto cmd = instance_commands::MakeExportFileCommand();
    CommandOptions opts;
    opts.positional_args = {"INST1"};
    opts.options["f"] = "/mnt/INST1/report.csv";
    opts.options["reason"] = "CLI提交导出原因";
    int rc = -1;
    RunAndCaptureStdout(cmd.get(), ctx, opts, &rc);
    CHECK(rc == 0);
    std::lock_guard<std::mutex> lock(agent.mutex);
    CHECK(agent.export_requests.size() == 2);
    CHECK(agent.export_requests.back().apply_reason() == "CLI提交导出原因");
  }

  // 5. CLI dv audit export-detail (table and --format json)
  {
    auto cmd = audit_commands::MakeExportDetailCommand();
    CommandOptions table_opts;
    table_opts.positional_args = {"APPLY_EXP_1"};
    int rc = -1;
    const std::string table_out = RunAndCaptureStdout(cmd.get(), ctx, table_opts, &rc);
    CHECK(rc == 0);
    CHECK(table_out.find(kExportHash) != std::string::npos);
    CHECK(table_out.find("季度审计报告导出") != std::string::npos);
    CHECK(table_out.find("包含敏感身份证号") != std::string::npos);

    CommandOptions json_opts;
    json_opts.positional_args = {"APPLY_EXP_1"};
    json_opts.format = "json";
    const std::string json_out = RunAndCaptureStdout(cmd.get(), ctx, json_opts, &rc);
    CHECK(rc == 0);
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json_out), &err);
    CHECK(err.error == QJsonParseError::NoError && doc.isArray());
    const QJsonArray arr = doc.array();
    CHECK(arr.size() == 1);
    const QJsonObject row = arr[0].toObject();
    CHECK(row.value(QStringLiteral("文件哈希")).toString().toStdString() == kExportHash);
    CHECK(row.value(QStringLiteral("申请原因")).toString() == QStringLiteral("季度审计报告导出"));
    CHECK(row.value(QStringLiteral("拒绝原因")).toString() == QStringLiteral("包含敏感身份证号"));
  }

  // 6. CLI dv audit whitelist-detail (table and --format json)
  {
    auto cmd = audit_commands::MakeWhitelistDetailCommand();
    CommandOptions table_opts;
    table_opts.positional_args = {"APPLY_WL_1"};
    int rc = -1;
    const std::string table_out = RunAndCaptureStdout(cmd.get(), ctx, table_opts, &rc);
    CHECK(rc == 0);
    CHECK(table_out.find("排查线上日志需要") != std::string::npos);
    CHECK(table_out.find("请缩小为细粒度命令行白名单") != std::string::npos);

    CommandOptions json_opts;
    json_opts.positional_args = {"APPLY_WL_1"};
    json_opts.format = "json";
    const std::string json_out = RunAndCaptureStdout(cmd.get(), ctx, json_opts, &rc);
    CHECK(rc == 0);
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json_out), &err);
    CHECK(err.error == QJsonParseError::NoError && doc.isArray());
    const QJsonArray arr = doc.array();
    CHECK(arr.size() == 1);
    const QJsonObject row = arr[0].toObject();
    CHECK(row.value(QStringLiteral("申请原因")).toString() == QStringLiteral("排查线上日志需要"));
    CHECK(row.value(QStringLiteral("拒绝原因")).toString() ==
          QStringLiteral("请缩小为细粒度命令行白名单"));
  }

  // 7. CLI dv domain create allows duplicate domain name (#IKWOB3)
  {
    auto cmd = domain_commands::MakeCreateCommand();
    CommandOptions opts;
    opts.options["n"] = "DemoDomain";
    opts.options["payer"] = "创建者";
    int rc = -1;
    RunAndCaptureStdout(cmd.get(), ctx, opts, &rc);
    CHECK(rc == 0);
    std::lock_guard<std::mutex> lock(agent.mutex);
    CHECK(agent.created_domain_names.size() == 1);
    CHECK(agent.created_domain_names.back() == "DemoDomain");
  }

  grpc_server->Shutdown();
  std::cout << "audit_detail_regression_contract passed\n";
  return 0;
}
