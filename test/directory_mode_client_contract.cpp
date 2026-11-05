// Safe client/HTTP contracts: a mock gRPC peer and disposable directories only.
#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <atomic>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

#include <grpcpp/grpcpp.h>
#include <httplib.h>

#include "cli/command.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "config/cli_config.h"
#include "dvagent.grpc.pb.h"
#include "web/api_routes.h"
#include "web/instance_create_policy.h"
#include "web/json_mapper.h"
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
  std::atomic<int> calls{0};
  std::atomic<int> creates{0};
  std::atomic<int> starts{0};
  std::atomic<int> deletes{0};
  std::atomic<bool> disk_failure{false};
  std::mutex mutex;
  wire::InstanceInfo instance;
  wire::InstanceInfo created;

  void Set(const wire::InstanceInfo& value) {
    std::lock_guard<std::mutex> lock(mutex);
    instance = value;
  }
  grpc::Status WhoAmI(grpc::ServerContext*, const wire::Empty*, wire::WhoAmIReply* out) override {
    ++calls;
    out->mutable_user()->set_user_id("user");
    return grpc::Status::OK;
  }
  grpc::Status EnsureSession(grpc::ServerContext*, const wire::Empty*,
                             wire::StatusReply*) override {
    ++calls;
    return grpc::Status::OK;
  }
  grpc::Status GetDomain(grpc::ServerContext*, const wire::DomainRef*,
                         wire::DomainReply* out) override {
    ++calls;
    auto* d = out->mutable_domain();
    d->set_domain_code("DOM");
    d->set_domain_name("domain");
    d->set_domain_type(2);
    d->set_domain_status(1);
    d->set_creator_user_id("user");
    return grpc::Status::OK;
  }
  grpc::Status ListDomains(grpc::ServerContext*, const wire::ListDomainsRequest*,
                           wire::DomainListReply* out) override {
    ++calls;
    auto* d = out->add_domains();
    d->set_domain_code("DOM");
    d->set_domain_name("domain");
    d->set_domain_type(2);
    d->set_domain_status(1);
    d->set_creator_user_id("user");
    return grpc::Status::OK;
  }
  grpc::Status DeleteInstance(grpc::ServerContext*, const wire::InstanceRef*,
                              wire::StatusReply*) override {
    ++calls;
    ++deletes;
    return grpc::Status::OK;
  }
  grpc::Status ListInstances(grpc::ServerContext*, const wire::ListInstancesRequest*,
                             wire::InstanceListReply* out) override {
    ++calls;
    std::lock_guard<std::mutex> lock(mutex);
    *out->add_instances() = instance;
    return grpc::Status::OK;
  }
  grpc::Status GetInstance(grpc::ServerContext*, const wire::InstanceRef*,
                           wire::InstanceReply* out) override {
    ++calls;
    std::lock_guard<std::mutex> lock(mutex);
    *out->mutable_instance() = instance;
    return grpc::Status::OK;
  }
  grpc::Status CreateInstance(grpc::ServerContext*, const wire::CreateInstanceRequest* req,
                              wire::InstanceReply* out) override {
    ++calls;
    ++creates;
    std::lock_guard<std::mutex> lock(mutex);
    created = req->info();
    *out->mutable_instance() = instance;
    out->mutable_instance()->set_instance_code("INS");
    return grpc::Status::OK;
  }
  grpc::Status StartInstance(grpc::ServerContext*, const wire::InstanceRef*,
                             wire::InstanceReply* out) override {
    ++calls;
    ++starts;
    std::lock_guard<std::mutex> lock(mutex);
    instance.set_access_active(true);
    *out->mutable_instance() = instance;
    return grpc::Status::OK;
  }
  grpc::Status ListBlockDevices(grpc::ServerContext*, const wire::Empty*,
                                wire::BlockDeviceListReply* out) override {
    ++calls;
    auto* disk = out->add_devices();
    disk->set_path("/dev/synthetic-only");
    disk->set_fs_type("ext4");
    disk->set_label("archive");
    disk->set_model("fixture");
    disk->set_eligible(true);
    if (disk_failure) {
      // Even a faulty peer carrying a row with an error must not yield HTTP success.
      out->mutable_status()->set_code(1);
      out->mutable_status()->set_message("disk discovery unavailable");
    }
    return grpc::Status::OK;
  }
  grpc::Status ResolvePath(grpc::ServerContext*, const wire::ResolvePathRequest* req,
                           wire::ResolvePathReply* out) override {
    ++calls;
    std::lock_guard<std::mutex> lock(mutex);
    out->set_canonical_path(req->path());
    if (req->path() == instance.directory_path() ||
        req->path().rfind(instance.directory_path() + "/", 0) == 0) {
      out->set_instance_code(instance.instance_code());
      out->set_mount_point(instance.directory_path());
      out->set_is_mount_root(req->path() == instance.directory_path());
    }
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

struct Capture {
  std::ostringstream stream;
  std::streambuf* old = std::cout.rdbuf(stream.rdbuf());
  ~Capture() { std::cout.rdbuf(old); }
};
}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir temp;
  CHECK(temp.isValid());
  qputenv("DV_DATA_DIR", temp.path().toUtf8());
  qunsetenv("DV_ENV");
  cli_config::SetEnvOverride(QStringLiteral("prod"));
  MockAgent mock;
  const QString socket = temp.path() + "/agent.sock";
  grpc::ServerBuilder builder;
  builder.AddListeningPort("unix://" + socket.toStdString(), grpc::InsecureServerCredentials());
  builder.RegisterService(&mock);
  auto server = builder.BuildAndStart();
  CHECK(server);
  bridge::DsccBridge bridge(socket);
  bridge::BackendClient backend(QString{});
  bridge::CasdoorClient casdoor(QString{});
  const cli_support::AppContext ctx{bridge, backend, casdoor};

  // Fields and legacy defaults are wire-stable.
  const auto* descriptor = wire::InstanceInfo::descriptor();
  CHECK(descriptor->FindFieldByName("storage_mode")->number() == 20);
  CHECK(descriptor->FindFieldByName("directory_path")->number() == 21);
  CHECK(descriptor->FindFieldByName("access_active")->number() == 22);
  CHECK(descriptor->FindFieldByName("directory_available")->number() == 23);
  wire::InstanceInfo legacy;
  legacy.set_instance_code("old");
  mock.Set(legacy);
  auto old = bridge.DetailInstance("old");
  CHECK(old && old->storage_mode == dscc::InstanceStorageMode::kEncryptedDevice);
  CHECK(old->directory_path.isEmpty() && !old->access_active && !old->directory_available);

  // Every invalid selector combination is rejected before session lookup/RPC.
  auto create = instance_commands::MakeCreateCommand();
  for (const auto& selectors : std::vector<std::map<std::string, std::string>>{
           {},
           {{"disk", ""}},
           {{"path", ""}},
           {{"disk", "/dev/mock"}, {"path", ""}},
           {{"disk", ""}, {"path", "/tmp"}},
           {{"disk", "/dev/mock"}, {"path", "/tmp"}},
           {{"path", "relative"}},
           {{"path", "/"}},
           {{"path", "/nonexistent/dv-directory-test"}},
           {{"disk", "/dev/mock"}, {"storage-mode", "99"}},
           {{"disk", "/dev/mock"}, {"storage_mode", "1"}}}) {
    CommandOptions options;
    options.options = selectors;
    options.options["d"] = "DOM";
    options.options["n"] = "new";
    options.force = true;
    const int before = mock.calls;
    CHECK(create->Run(ctx, options) == 2);
    CHECK(mock.calls == before);
  }

  const QString root = temp.path() + "/existing";
  CHECK(QDir().mkdir(root));
  QFile marker(root + "/marker");
  CHECK(marker.open(QIODevice::WriteOnly));
  marker.write("keep");
  marker.close();
  const QString alias = temp.path() + "/alias";
  CHECK(QFile::link(root, alias));
  CommandOptions options;
  options.force = true;
  options.options = {{"d", "DOM"}, {"n", "new"}, {"path", alias.toStdString()}};
  const int before_login = mock.calls;
  CHECK(create->Run(ctx, options) == 3);
  CHECK(mock.calls == before_login);

  bridge::Session session;
  session.user_id = "user";
  session.user_name = "user";
  session.owner = "test";
  session.access_token = "mock-token";
  CHECK(bridge::session_store::Save(session));
  wire::InstanceInfo directory;
  directory.set_instance_code("INS");
  directory.set_instance_name("existing");
  directory.set_domain_code("DOM");
  directory.set_creator_user_id("user");
  directory.set_storage_mode(wire::INSTANCE_STORAGE_MODE_DIRECTORY);
  directory.set_directory_path(root.toStdString());
  directory.set_directory_available(true);
  directory.set_access_active(true);
  directory.set_mounted(false);
  directory.set_mount_point(root.toStdString());
  directory.set_instance_status(3);
  mock.Set(directory);
  {
    Capture capture;
    CHECK(create->Run(ctx, options) == 0);
    CHECK(capture.stream.str().find("LUKS") != std::string::npos);
    CHECK(capture.stream.str().find("NAS") != std::string::npos);
  }
  CHECK(mock.starts == 1);  // Backend running status must still enter idempotent start.
  {
    std::lock_guard<std::mutex> lock(mock.mutex);
    CHECK(mock.created.storage_mode() == wire::INSTANCE_STORAGE_MODE_DIRECTORY);
    CHECK(mock.created.directory_path() == QFileInfo(root).canonicalFilePath().toStdString());
    CHECK(mock.created.disk_partition().empty() && mock.created.volumn_id().empty());
    CHECK(!mock.created.access_active() && !mock.created.directory_available());
  }
  CHECK(marker.open(QIODevice::ReadOnly));
  CHECK(marker.readAll() == "keep");
  marker.close();

  // Facade round trip and directory status must not mistake mounted=false for inactivity.
  auto info = bridge.DetailInstance("INS");
  CHECK(info);
  CHECK(info->storage_mode == dscc::InstanceStorageMode::kDirectory);
  CHECK(info->directory_path == root && info->access_active && info->directory_available &&
        !info->mounted);
  CHECK(bridge::IsInstanceLocallyAvailable(*info));
  auto unavailable = *info;
  unavailable.directory_available = false;
  CHECK(!bridge::IsInstanceLocallyAvailable(unavailable));
  unavailable = *info;
  unavailable.directory_path.clear();
  CHECK(!bridge::IsInstanceLocallyAvailable(unavailable));
  CHECK(instance_commands::InstanceStatusDisplayText(*info).find("未挂载") == std::string::npos);
  auto json = web::ToJson(*info);
  CHECK(json.value("storageMode").toString() == "directory");
  CHECK(json.value("directoryPath").toString() == root);
  CHECK(json.value("accessActive").toBool() && json.value("directoryAvailable").toBool());
  const int starts = mock.starts;
  CommandOptions ref;
  ref.positional_args = {"INS"};
  ref.force = true;
  CHECK(instance_commands::MakeStartCommand()->Run(ctx, ref) == 0);
  CHECK(mock.starts == starts);  // Active directory already running; no second RPC.
  {
    Capture capture;
    CommandOptions resolve;
    resolve.positional_args = {root.toStdString()};
    resolve.format = "json";
    CHECK(instance_commands::MakeResolveCommand()->Run(ctx, resolve) == 0);
    CHECK(capture.stream.str().find("\"access_active\":true") != std::string::npos);
    CHECK(capture.stream.str().find("\"mounted\":false") != std::string::npos);
  }
  {
    Capture capture;
    CommandOptions show = ref;
    show.options["section"] = "info";
    CHECK(instance_commands::MakeShowCommand()->Run(ctx, show) == 0);
    CHECK(capture.stream.str().find("LUKS") != std::string::npos);
    CHECK(capture.stream.str().find(root.toStdString()) != std::string::npos);
    CommandOptions list;
    list.format = "json";
    CHECK(instance_commands::MakeListCommand()->Run(ctx, list) == 0);
    CHECK(capture.stream.str().find("directory_available") != std::string::npos);
    CHECK(capture.stream.str().find("access_active") != std::string::npos);
  }
  directory.set_access_active(false);
  mock.Set(directory);
  {
    Capture capture;
    CommandOptions resolve;
    resolve.positional_args = {root.toStdString()};
    resolve.format = "json";
    CHECK(instance_commands::MakeResolveCommand()->Run(ctx, resolve) == 7);
    CHECK(capture.stream.str().find("instance_access_inactive") != std::string::npos);
  }

  CHECK(instance_commands::MakeStartCommand()->Run(ctx, ref) == 0);
  CHECK(mock.starts == starts + 1);  // mounted=false still allows an inactive directory recovery.
  directory.set_directory_available(false);
  directory.set_locality(bridge::kInstanceLocalityDeviceMissing);
  directory.set_directory_path((temp.path() + "/missing-original-mount").toStdString());
  mock.Set(directory);
  const int deleted = mock.deletes;
  CHECK(instance_commands::MakeDeleteInstanceCommand()->Run(ctx, ref) == 0);
  CHECK(mock.deletes == deleted + 1);
  CHECK(!QFileInfo::exists(QString::fromStdString(directory.directory_path())));
  CHECK(QFileInfo::exists(marker.fileName()));
  directory.clear_directory_path();
  directory.set_locality(bridge::kInstanceLocalityNotOnThisMachine);
  mock.Set(directory);
  CHECK(instance_commands::MakeDeleteInstanceCommand()->Run(ctx, ref) == 7);
  CHECK(mock.deletes == deleted + 1);

  // Unknown modes and mismatched creation fields fail closed without an RPC.
  const int creates = mock.creates;
  dscc::InstanceInfo invalid;
  invalid.storage_mode = static_cast<dscc::InstanceStorageMode>(99);
  CHECK(!bridge.CreateInstance(invalid, {}, 0).ok);
  invalid.storage_mode = dscc::InstanceStorageMode::kEncryptedDevice;
  invalid.disk_partition = "/dev/mock";
  invalid.directory_path = root;
  CHECK(!bridge.CreateInstance(invalid, {}, 0).ok);
  invalid.storage_mode = dscc::InstanceStorageMode::kDirectory;
  invalid.disk_partition.clear();
  invalid.volumn_id = "block-uuid";
  CHECK(!bridge.CreateInstance(invalid, {}, 0).ok);
  invalid.volumn_id.clear();
  for (const QString& path : {QString(), QStringLiteral("relative"), QStringLiteral("/"),
                              root + QChar(0) + QStringLiteral("suffix")}) {
    invalid.directory_path = path;
    CHECK(!bridge.CreateInstance(invalid, {}, 0).ok);
  }
  CHECK(mock.creates == creates);
  directory.set_storage_mode(static_cast<wire::InstanceStorageMode>(99));
  mock.Set(directory);
  CHECK(!bridge.DetailInstance("INS"));
  bridge::OpResult status;
  CHECK(bridge.ListInstances("DOM", &status).isEmpty() && !status.ok);

  // Encrypted-device defaults remain unchanged on creation.
  dscc::InstanceInfo disk;
  disk.disk_partition = "/dev/mock";
  CHECK(bridge.CreateInstance(disk, {}, 0).ok);
  {
    std::lock_guard<std::mutex> lock(mock.mutex);
    CHECK(mock.created.storage_mode() == wire::INSTANCE_STORAGE_MODE_ENCRYPTED_DEVICE);
    CHECK(mock.created.directory_path().empty() && mock.created.disk_partition() == "/dev/mock");
  }

  // Real HTTP routing rejects directory keys of any JSON type, before any bridge call.
  HttpFixture http;
  web::RegisterApiRoutes(&http.server, ctx);
  const int port = http.server.bind_to_any_port("127.0.0.1");
  CHECK(port > 0);
  http.worker = std::thread([&]() { http.server.listen_after_bind(); });
  httplib::Client client("127.0.0.1", port);
  client.set_connection_timeout(5);
  for (const char* key : {"directoryPath", "directory_path", "path", "storage_mode"}) {
    for (const QJsonValue& value :
         {QJsonValue("/tmp"), QJsonValue(""), QJsonValue(QJsonValue::Null), QJsonValue(false),
          QJsonValue(1)}) {
      QJsonObject payload{{"diskPartition", "/dev/mock"}, {key, value}};
      CHECK(!web::IsDeviceOnlyInstanceCreate(payload));
      const int before = mock.calls;
      auto response = client.Post("/api/instances", QJsonDocument(payload).toJson().toStdString(),
                                  "application/json");
      CHECK(response && response->status == 400);
      CHECK(mock.calls == before);
    }
  }
  for (const QJsonValue& mode :
       {QJsonValue("directory"), QJsonValue(""), QJsonValue("ENCRYPTED_DEVICE"), QJsonValue(0),
        QJsonValue(QJsonValue::Null), QJsonValue(true)}) {
    QJsonObject payload{{"diskPartition", "/dev/mock"}, {"storageMode", mode}};
    const int before = mock.calls;
    auto response = client.Post("/api/instances", QJsonDocument(payload).toJson().toStdString(),
                                "application/json");
    CHECK(response && response->status == 400);
    CHECK(mock.calls == before);
  }
  {
    // Real authentication confined to the disposable DV_DATA_DIR; the cookie
    // identity matches MockAgent::WhoAmI rather than bypassing the guard.
    const int before = mock.calls;
    auto response = client.Get("/api/fs/disks");
    CHECK(response && response->status == 401 && mock.calls == before);
    QString auth_error;
    CHECK(web::SessionSigner::Init(&auth_error));
    const httplib::Headers headers{
        {"Cookie",
         std::string(web::SessionSigner::kCookieName) + "=" +
             web::SessionSigner::Issue(QStringLiteral("user"), QStringLiteral("fixture"), 3600)}};
    response = client.Get("/api/fs/disks", headers);
    CHECK(response && response->status == 200);
    const auto body = QJsonDocument::fromJson(QByteArray::fromStdString(response->body)).object();
    const auto devices = body.value("devices").toArray();
    CHECK(devices.size() == 1 && devices[0].toObject().value("fsType").toString() == "ext4");
    CHECK(devices[0].toObject().value("eligible").toBool());
    CHECK(devices[0].toObject().value("label").toString() == "archive");
    mock.disk_failure = true;
    response = client.Get("/api/fs/disks", headers);
    CHECK(response && response->status == 500);
    const auto failure =
        QJsonDocument::fromJson(QByteArray::fromStdString(response->body)).object();
    CHECK(failure.value("code").toInt() == 1);
    CHECK(failure.value("message").toString() == "disk discovery unavailable");
    CHECK(!failure.contains("devices") &&
          response->body.find("synthetic-only") == std::string::npos);
    mock.disk_failure = false;
  }
  CHECK(web::IsDeviceOnlyInstanceCreate(QJsonObject{{"diskPartition", "/dev/mock"}}));
  CHECK(web::IsDeviceOnlyInstanceCreate(QJsonObject{{"storageMode", "encrypted_device"}}));
  CHECK(QFileInfo::exists(marker.fileName()));
  server->Shutdown();
  std::cout << "directory_mode_client_contract passed (mock RPC/HTTP, disposable paths only)\n";
  return 0;
}
