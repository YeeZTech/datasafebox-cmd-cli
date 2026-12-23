// Regression contracts for R5B-DEF-02 (daemon-side argv whitelist resolution for
// dvwebd) and R4-DEF-01 (Web API strict validation + CLI remove-whitelist active
// filtering and --file-code / --apply-code disambiguation).
#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <atomic>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <grpcpp/grpcpp.h>
#include <httplib.h>

#include "bridge/argv_whitelist_input.h"
#include "bridge/backend_client.h"
#include "bridge/casdoor_client.h"
#include "cli/command.h"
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
  std::atomic<int> resolve_calls{0};
  std::atomic<int> add_whitelist_calls{0};
  std::atomic<int> create_instance_calls{0};
  std::mutex mutex;
  wire::InstanceInfo instance;
  std::vector<wire::AuditInfo> audits;
  std::vector<std::string> removed_file_codes;
  wire::WhitelistRequest last_add_whitelist;
  wire::CreateInstanceRequest last_create_instance;
  // When true, ResolveArgvWhitelist simulates a daemon-only path (e.g. under
  // /root) that dvwebd could not stat, returning exec_path + arg_file_indexes={1}.
  std::atomic<bool> simulate_daemon_only_helper{false};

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
    d->set_domain_code("DOM");
    d->set_domain_name("domain");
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

  grpc::Status ListAudits(grpc::ServerContext*, const wire::ListAuditsRequest*,
                          wire::AuditListReply* out) override {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto& a : audits) {
      *out->add_audits() = a;
    }
    return grpc::Status::OK;
  }

  grpc::Status ResolveArgvWhitelist(grpc::ServerContext*,
                                    const wire::ResolveArgvWhitelistRequest* req,
                                    wire::ResolveArgvWhitelistReply* reply) override {
    ++resolve_calls;
    if (simulate_daemon_only_helper) {
      reply->set_exec_path("/usr/bin/python3.8");
      auto* wl = reply->mutable_argv_whitelist();
      for (const auto& arg : req->argv()) {
        wl->add_argv(arg);
      }
      wl->set_match_mode(req->allow_extra_args() ? 1 : 0);
      wl->add_arg_file_indexes(1);
      reply->add_auto_detected_file_indexes(1);
      return grpc::Status::OK;
    }
    bridge::ArgvWhitelistInput input;
    for (const auto& arg : req->argv()) {
      input.argv.push_back(arg);
    }
    input.allow_extra_args = req->allow_extra_args();
    for (int32_t idx : req->arg_file_indexes()) {
      input.file_indexes.push_back(static_cast<int>(idx));
    }
    for (int32_t idx : req->no_arg_file_indexes()) {
      input.no_file_indexes.push_back(static_cast<int>(idx));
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
    for (int idx : parse.spec.arg_file_indexes) {
      wl->add_arg_file_indexes(static_cast<uint32_t>(idx));
    }
    return grpc::Status::OK;
  }

  grpc::Status AddWhitelist(grpc::ServerContext*, const wire::WhitelistRequest* req,
                            wire::StatusReply*) override {
    ++add_whitelist_calls;
    std::lock_guard<std::mutex> lock(mutex);
    last_add_whitelist = *req;
    return grpc::Status::OK;
  }

  grpc::Status CreateInstance(grpc::ServerContext*, const wire::CreateInstanceRequest* req,
                              wire::InstanceReply* out) override {
    ++create_instance_calls;
    std::lock_guard<std::mutex> lock(mutex);
    last_create_instance = *req;
    out->mutable_instance()->set_instance_code("I_CREATED");
    return grpc::Status::OK;
  }

  grpc::Status RemoveWhitelist(grpc::ServerContext*, const wire::WhitelistRef* req,
                               wire::StatusReply*) override {
    std::lock_guard<std::mutex> lock(mutex);
    removed_file_codes.push_back(req->file_code());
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

wire::InstanceApplyFileInfo MakeAclFile(const std::string& file_code, const std::string& path,
                                        const std::vector<std::string>& argv, uint32_t match_mode) {
  wire::InstanceApplyFileInfo f;
  f.set_file_code(file_code);
  f.set_file_path(path);
  f.set_file_name("python3.8");
  f.set_is_master(1);
  auto* wl = f.mutable_argv_whitelist();
  for (const auto& a : argv) {
    wl->add_argv(a);
  }
  wl->set_match_mode(match_mode);
  return f;
}

wire::AuditInfo MakeAudit(const std::string& apply_code, const std::string& file_code,
                          const std::string& instance_code, uint32_t status) {
  wire::AuditInfo a;
  a.set_apply_code(apply_code);
  a.set_file_code(file_code);
  a.set_instance_code(instance_code);
  a.set_file_name("python3.8");
  a.set_status(status);
  a.set_is_master(true);
  return a;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);
  QTemporaryDir temp;
  CHECK(temp.isValid());
  qputenv("DV_DATA_DIR", temp.path().toUtf8());
  const std::string socket = (temp.path() + "/agent.sock").toStdString();
  qputenv("DV_AGENT_SOCKET", socket.c_str());

  MockAgent mock;
  wire::InstanceInfo inst;
  inst.set_instance_code("I1");
  inst.set_domain_code("DOM");
  inst.set_instance_name("inst1");
  inst.set_creator_user_id("user");
  inst.set_can_manage(true);
  inst.set_instance_status(3);  // running
  inst.set_locality(bridge::kInstanceLocalityAvailable);
  {
    std::lock_guard<std::mutex> lock(mock.mutex);
    mock.instance = inst;
  }

  grpc::ServerBuilder builder;
  builder.AddListeningPort("unix://" + socket, grpc::InsecureServerCredentials());
  builder.RegisterService(&mock);
  auto server = builder.BuildAndStart();
  CHECK(server != nullptr);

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

  // ---- Part 1: Web API R5B-DEF-02 & R4-DEF-01 ----
  HttpFixture http;
  web::RegisterApiRoutes(&http.server, ctx);
  const int port = http.server.bind_to_any_port("127.0.0.1");
  CHECK(port > 0);
  http.worker = std::thread([&]() { http.server.listen_after_bind(); });
  httplib::Client client("127.0.0.1", port);
  client.set_connection_timeout(5);

  QString auth_error;
  CHECK(web::SessionSigner::Init(&auth_error));
  const httplib::Headers headers{
      {"Cookie",
       std::string(web::SessionSigner::kCookieName) + "=" +
           web::SessionSigner::Issue(QStringLiteral("user"), QStringLiteral("fixture"), 3600)}};

  // 1a. Daemon-side resolution: a path dvwebd cannot stat is resolved by the daemon RPC.
  mock.simulate_daemon_only_helper = true;
  {
    QJsonObject payload{
        {"argv", QJsonArray{"/usr/bin/python3", "/root/daemon-only/helper.py", "/mnt/I1/a.txt"}},
        {"matchMode", "exact"}};
    auto res = client.Post("/api/instances/I1/whitelist", headers,
                           QJsonDocument(payload).toJson().toStdString(), "application/json");
    CHECK(res && res->status == 200);
    CHECK(mock.resolve_calls == 1);
    CHECK(mock.add_whitelist_calls == 1);
    std::lock_guard<std::mutex> lock(mock.mutex);
    CHECK(mock.last_add_whitelist.file_path() == "/usr/bin/python3.8");
    CHECK(mock.last_add_whitelist.argv_whitelist().arg_file_indexes_size() == 1);
    CHECK(mock.last_add_whitelist.argv_whitelist().arg_file_indexes(0) == 1);
  }

  // 1b. Same for POST /api/instances with whitelistArgv.
  {
    QJsonObject payload{
        {"domainCode", "DOM"},
        {"instanceName", "new_inst"},
        {"diskPartition", "/dev/sdd"},
        {"expireDate", "2027-06-30"},
        {"whitelistArgv", QJsonArray{"/usr/bin/python3", "/root/daemon-only/helper.py"}},
        {"whitelistMatchMode", "prefix"}};
    auto res = client.Post("/api/instances", headers, QJsonDocument(payload).toJson().toStdString(),
                           "application/json");
    CHECK(res && res->status == 200);
    CHECK(mock.resolve_calls == 2);
    CHECK(mock.create_instance_calls == 1);
    std::lock_guard<std::mutex> lock(mock.mutex);
    CHECK(mock.last_create_instance.whitelist_path() == "/usr/bin/python3.8");
    CHECK(mock.last_create_instance.argv_whitelist().match_mode() == 1);
    CHECK(mock.last_create_instance.argv_whitelist().arg_file_indexes_size() == 1);
  }
  mock.simulate_daemon_only_helper = false;

  // 1c. Invalid matchMode, invalid index types, index 0, out-of-range noArgFileIndexes, conflict.
  const int add_before_invalid = mock.add_whitelist_calls;
  const std::vector<QJsonObject> bad_whitelists = {
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}}, {"matchMode", "bogus"}},
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}}, {"matchMode", 123}},
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}}, {"argFileIndexes", QJsonArray{0}}},
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}},
                  {"noArgFileIndexes", QJsonArray{99}}},
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}},
                  {"argFileIndexes", QJsonArray{1}},
                  {"noArgFileIndexes", QJsonArray{1}}},
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}},
                  {"argFileIndexes", QJsonArray{"1"}}},
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}}, {"argFileIndexes", 1}},
      QJsonObject{{"argv", QJsonArray{"/bin/sh", "/etc/hosts"}},
                  {"noArgFileIndexes", QJsonArray{1.5}}},
  };
  for (const QJsonObject& bad : bad_whitelists) {
    auto res = client.Post("/api/instances/I1/whitelist", headers,
                           QJsonDocument(bad).toJson().toStdString(), "application/json");
    CHECK(res && res->status == 400);
  }
  CHECK(mock.add_whitelist_calls == add_before_invalid);

  // Invalid whitelistMatchMode on POST /api/instances must also be refused with 400.
  {
    const int create_before = mock.create_instance_calls;
    QJsonObject bad_create{{"domainCode", "DOM"},
                           {"instanceName", "bad_inst"},
                           {"diskPartition", "/dev/sdd"},
                           {"expireDate", "2027-06-30"},
                           {"whitelistArgv", QJsonArray{"/bin/sh", "/etc/hosts"}},
                           {"whitelistMatchMode", "bogus"}};
    auto res = client.Post("/api/instances", headers,
                           QJsonDocument(bad_create).toJson().toStdString(), "application/json");
    CHECK(res && res->status == 400);
    CHECK(mock.create_instance_calls == create_before);
  }

  // ---- Part 2: CLI remove-whitelist R4-DEF-01 ----
  auto remove_cmd = instance_commands::MakeRemoveWhitelistCommand();
  const std::vector<std::string> same_argv = {"/usr/bin/python3", "/opt/a.py"};

  // 2a. Approved + Rejected with identical argv: rejected is ignored, approved is removed.
  {
    std::lock_guard<std::mutex> lock(mock.mutex);
    mock.instance.clear_instance_apply_files();
    *mock.instance.add_instance_apply_files() = MakeAclFile("F_REJ", "/bin/sh", same_argv, 0);
    *mock.instance.add_instance_apply_files() = MakeAclFile("F_OK", "/bin/sh", same_argv, 0);
    mock.audits = {MakeAudit("A_REJ", "F_REJ", "I1", 2), MakeAudit("A_OK", "F_OK", "I1", 1)};
    mock.removed_file_codes.clear();
  }
  {
    CommandOptions opts;
    opts.positional_args = {"I1"};
    opts.options["p"] = "/bin/sh";
    opts.trailing_args = same_argv;
    CHECK(remove_cmd->Run(ctx, opts) == 0);
    std::lock_guard<std::mutex> lock(mock.mutex);
    CHECK(mock.removed_file_codes.size() == 1 && mock.removed_file_codes[0] == "F_OK");
  }

  // 2b. Explicitly targeting a rejected file-code returns invalid state (7), not removal.
  {
    CommandOptions opts;
    opts.positional_args = {"I1"};
    opts.options["file-code"] = "F_REJ";
    CHECK(remove_cmd->Run(ctx, opts) == 7);
  }

  // 2c. Two approved entries with identical argv (e.g., exact vs prefix):
  //     cmdline alone is ambiguous (rc=2), --file-code and --apply-code resolve unambiguously.
  {
    std::lock_guard<std::mutex> lock(mock.mutex);
    mock.instance.clear_instance_apply_files();
    *mock.instance.add_instance_apply_files() = MakeAclFile("F_EXACT", "/bin/sh", same_argv, 0);
    *mock.instance.add_instance_apply_files() = MakeAclFile("F_PREFIX", "/bin/sh", same_argv, 1);
    mock.audits = {MakeAudit("A_EXACT", "F_EXACT", "I1", 1),
                   MakeAudit("A_PREFIX", "F_PREFIX", "I1", 1)};
    mock.removed_file_codes.clear();
  }
  {
    CommandOptions ambiguous;
    ambiguous.positional_args = {"I1"};
    ambiguous.options["p"] = "/bin/sh";
    ambiguous.trailing_args = same_argv;
    CHECK(remove_cmd->Run(ctx, ambiguous) == 2);
    CHECK(mock.removed_file_codes.empty());

    CommandOptions by_file;
    by_file.positional_args = {"I1"};
    by_file.options["file-code"] = "F_PREFIX";
    CHECK(remove_cmd->Run(ctx, by_file) == 0);

    CommandOptions by_apply;
    by_apply.positional_args = {"I1"};
    by_apply.options["apply-code"] = "A_EXACT";
    CHECK(remove_cmd->Run(ctx, by_apply) == 0);

    std::lock_guard<std::mutex> lock(mock.mutex);
    CHECK(mock.removed_file_codes.size() == 2);
    CHECK(mock.removed_file_codes[0] == "F_PREFIX");
    CHECK(mock.removed_file_codes[1] == "F_EXACT");
  }

  server->Shutdown();
  std::cout << "whitelist_regression_contract passed\n";
  return 0;
}
