// 守护进程启动期契约：
//  1) RestoreSession() 遇到已过期 JWT 时直接跳过恢复，不初始化 CoreLib、不请求 OpenBao；
//  2) 默认系统套接字目录（/run/dvagent）非 root 启动判定；
//  3) 锁文件已被占用（重复启动）时返回明确错误且标记不上报 Sentry。
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>
#include <string>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include "bridge/app_paths.h"
#include "bridge/backend_client.h"
#include "bridge/dscc_bridge.h"
#include "bridge/session_store.h"
#include "daemon/bridge_executor.h"
#include "daemon/dvagent_daemon.h"
#include "daemon/dvagent_service.h"
#include "daemon/event_dispatcher.h"
#include "daemon/instance_monitor.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

QString MakeExpiredJwt() {
  QJsonObject claims;
  claims.insert(QStringLiteral("exp"),
                static_cast<double>(QDateTime::currentSecsSinceEpoch() - 3600));
  const QByteArray payload =
      QJsonDocument(claims)
          .toJson(QJsonDocument::Compact)
          .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
  return QStringLiteral("header.") + QString::fromLatin1(payload) + QStringLiteral(".signature");
}

}  // namespace

int main(int argc, char* argv[]) {
  QTemporaryDir data_tmp;
  CHECK_OR_FAIL(data_tmp.isValid(), "failed to create temp data dir");
  const std::string data_dir = data_tmp.path().toStdString();
  ::setenv("DV_DATA_DIR", data_dir.c_str(), 1);
  // 确保测试不会触达任何真实 Sentry 或 OpenBao 端点。
  ::setenv("DV_SENTRY_DSN", "", 1);
  ::setenv("DSCC_OPENBAO_URL", "http://127.0.0.1:1", 1);

  QCoreApplication app(argc, argv);

  // ---- 1. IsSystemSocketDirRequiringRoot ----
  CHECK_OR_FAIL(daemon_rt::IsSystemSocketDirRequiringRoot("/run/dvagent", 1000),
                "non-root on /run/dvagent must require root");
  CHECK_OR_FAIL(daemon_rt::IsSystemSocketDirRequiringRoot("/run/dvagent/", 1000),
                "non-root on /run/dvagent/ must require root");
  CHECK_OR_FAIL(daemon_rt::IsSystemSocketDirRequiringRoot("/run/dvagent/sub", 1000),
                "non-root on /run/dvagent/sub must require root");
  CHECK_OR_FAIL(!daemon_rt::IsSystemSocketDirRequiringRoot("/run/dvagent", 0),
                "root on /run/dvagent must be allowed");
  CHECK_OR_FAIL(!daemon_rt::IsSystemSocketDirRequiringRoot("/tmp/dvagent-test", 1000),
                "non-root on custom socket dir must be allowed for testing");
  CHECK_OR_FAIL(!daemon_rt::IsSystemSocketDirRequiringRoot("/run/dvagent-other", 1000),
                "sibling path must not match /run/dvagent prefix");

  // ---- 2. Duplicate instance lock -> report_to_sentry == false ----
  {
    QTemporaryDir sock_tmp;
    CHECK_OR_FAIL(sock_tmp.isValid(), "failed to create temp socket dir");
    const std::string sock_dir = sock_tmp.path().toStdString();
    const std::string lock_path = sock_dir + "/dvagentd.lock";
    const int holder_fd = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0600);
    CHECK_OR_FAIL(holder_fd >= 0, "failed to create holder lock file");
    CHECK_OR_FAIL(::flock(holder_fd, LOCK_EX | LOCK_NB) == 0, "failed to acquire holder flock");

    daemon_rt::DvAgentDaemon daemon;
    std::string error;
    bool report_to_sentry = true;
    const bool started = daemon.Start(sock_dir + "/dvagent.sock", &error, &report_to_sentry);
    ::flock(holder_fd, LOCK_UN);
    ::close(holder_fd);

    CHECK_OR_FAIL(!started, "Start must fail when lock is already held");
    CHECK_OR_FAIL(!report_to_sentry, "duplicate instance conflict must not report to Sentry");
    CHECK_OR_FAIL(error.find("另一个 dvagentd 实例已在运行") != std::string::npos,
                  "unexpected duplicate lock error: " + error);
  }

  // ---- 3. RestoreSession skips expired JWT without initializing CoreLib ----
  {
    bridge::Session expired;
    expired.user_id = QStringLiteral("expired-user-1");
    expired.user_name = QStringLiteral("dsid_expired");
    expired.display_name = QStringLiteral("Expired User");
    expired.owner = QStringLiteral("dianshu");
    expired.access_token = MakeExpiredJwt();
    expired.refresh_token = QStringLiteral("refresh-token");
    expired.server_url = QStringLiteral("http://127.0.0.1:1");
    expired.login_time = QStringLiteral("2026-10-01 00:00:00");
    QString save_error;
    CHECK_OR_FAIL(bridge::session_store::Save(expired, &save_error),
                  "failed to persist expired session: " + save_error.toStdString());

    daemon_rt::BridgeExecutor executor;
    std::unique_ptr<bridge::DsccBridge> bridge;
    std::unique_ptr<bridge::BackendClient> backend;
    executor.RunVoid([&]() {
      bridge = std::make_unique<bridge::DsccBridge>();
      backend = std::make_unique<bridge::BackendClient>(QStringLiteral("http://127.0.0.1:1"));
    });
    daemon_rt::EventDispatcher dispatcher;
    daemon_rt::InstanceMonitor monitor;
    daemon_rt::DvAgentServiceImpl service(executor, *bridge, *backend, dispatcher, monitor);

    service.RestoreSession();

    bool ready = true;
    executor.RunVoid([&]() {
      ready = bridge->Ready();
      bridge->Shutdown();
    });
    CHECK_OR_FAIL(!ready, "RestoreSession must skip expired JWT and leave bridge uninitialized");
    CHECK_OR_FAIL(!QFileInfo::exists(app_paths::UserDomainDbPath(expired.user_id)),
                  "RestoreSession must not create domain.db for an expired JWT");
    CHECK_OR_FAIL(!QFileInfo::exists(app_paths::MetaDbPath()),
                  "RestoreSession must not open meta.db for an expired JWT");
  }

  // ---- 4. EventDispatcher data-change fan-out for Soketi / SSE ----
  {
    daemon_rt::EventDispatcher dispatcher;
    auto sub = dispatcher.AddDataChangeSubscriber();
    dvagent::v1::DataChangeEvent pushed;
    pushed.set_kind("message");
    pushed.set_event_type("MSG_CREATE_INSTANCE");
    pushed.set_message_code("M_TEST_1");
    pushed.set_message("hello");
    dispatcher.OnDataChange(pushed);

    dvagent::v1::DataChangeEvent received;
    CHECK_OR_FAIL(sub->WaitPop(&received, 500), "expected data change event");
    CHECK_OR_FAIL(received.kind() == "message", "kind mismatch");
    CHECK_OR_FAIL(received.event_type() == "MSG_CREATE_INSTANCE", "event_type mismatch");
    CHECK_OR_FAIL(received.message_code() == "M_TEST_1", "message_code mismatch");
    dispatcher.RemoveDataChangeSubscriber(sub);
    CHECK_OR_FAIL(!sub->WaitPop(&received, 10), "stopped subscriber should not pop");
  }

  std::cout << "daemon_startup_contract: ok" << std::endl;
  return 0;
}
