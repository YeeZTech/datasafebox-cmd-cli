// Message command contracts: mock gRPC peer only, no real daemon or network.
#include <QCoreApplication>
#include <QTemporaryDir>
#include <atomic>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <grpcpp/grpcpp.h>

#include "cli/command.h"
#include "cli/commands/message/actions.h"
#include "cli/sdk_facade.h"
#include "config/cli_config.h"
#include "dvagent.grpc.pb.h"

#define CHECK(condition)                                                \
  do {                                                                  \
    if (!(condition)) {                                                 \
      std::cerr << "failed at " << __LINE__ << ": " #condition << '\n'; \
      return 1;                                                         \
    }                                                                   \
  } while (false)

namespace {
namespace wire = dvagent::v1;

class MockMessageAgent final : public wire::DvAgent::Service {
 public:
  std::atomic<int> read_calls{0};
  std::mutex mutex;
  std::vector<wire::MessageInfo> messages;
  std::string last_read_code;
  bool fail_read = false;
  std::string fail_read_error = "backend unavailable";

  void SetMessages(std::vector<wire::MessageInfo> items) {
    std::lock_guard<std::mutex> lock(mutex);
    messages = std::move(items);
  }

  grpc::Status WhoAmI(grpc::ServerContext*, const wire::Empty*, wire::WhoAmIReply* out) override {
    out->mutable_user()->set_user_id("user");
    return grpc::Status::OK;
  }

  grpc::Status EnsureSession(grpc::ServerContext*, const wire::Empty*,
                             wire::StatusReply*) override {
    return grpc::Status::OK;
  }

  grpc::Status ListMessages(grpc::ServerContext*, const wire::Empty*,
                            wire::MessageListReply* out) override {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto& item : messages) {
      *out->add_messages() = item;
    }
    return grpc::Status::OK;
  }

  grpc::Status ReadMessage(grpc::ServerContext*, const wire::MessageRef* req,
                           wire::StatusReply* out) override {
    ++read_calls;
    std::lock_guard<std::mutex> lock(mutex);
    last_read_code = req->message_code();
    if (fail_read) {
      out->set_code(1);
      out->set_message(fail_read_error);
      return grpc::Status::OK;
    }
    for (auto& item : messages) {
      if (item.message_code() == req->message_code()) {
        item.set_read_status(1);
      }
    }
    return grpc::Status::OK;
  }
};

struct StreamCapture {
  std::ostringstream out;
  std::ostringstream err;
  std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
  std::streambuf* old_err = std::cerr.rdbuf(err.rdbuf());
  ~StreamCapture() {
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
  }
};

wire::MessageInfo MakeMessage(const std::string& code, const std::string& content,
                              uint32_t read_status) {
  wire::MessageInfo msg;
  msg.set_recipient("user");
  msg.set_message_code(code);
  msg.set_content(content);
  msg.set_type(1);
  msg.set_created_at(1797852122000ULL);
  msg.set_time(1797852122000ULL);
  msg.set_read_status(read_status);
  return msg;
}

}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir temp;
  CHECK(temp.isValid());
  qputenv("DV_DATA_DIR", temp.path().toUtf8());
  qunsetenv("DV_ENV");
  cli_config::SetEnvOverride(QStringLiteral("prod"));

  bridge::Session session;
  session.user_id = "user";
  session.user_name = "user";
  session.owner = "test";
  session.access_token = "mock-token";
  CHECK(bridge::session_store::Save(session));

  MockMessageAgent mock;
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
  auto show = message_commands::MakeShowCommand();

  mock.SetMessages({
      MakeMessage("MSG_UNREAD", "消息正文A", 0),
      MakeMessage("MSG_READ", "消息正文B", 1),
      MakeMessage("MSG_FAIL", "消息正文C", 0),
  });

  // 1. Missing message code -> exit 2, no ReadMessage RPC.
  {
    CommandOptions options;
    StreamCapture capture;
    CHECK(show->Run(ctx, options) == 2);
    CHECK(mock.read_calls == 0);
  }

  // 2. Non-existent message -> exit 5, no ReadMessage RPC.
  {
    CommandOptions options;
    options.positional_args = {"MSG_MISSING"};
    StreamCapture capture;
    CHECK(show->Run(ctx, options) == 5);
    CHECK(mock.read_calls == 0);
  }

  // 3. Unread message + ReadMessage succeeds -> calls ReadMessage, shows 已读, no warning, exit 0.
  {
    CommandOptions options;
    options.positional_args = {"MSG_UNREAD"};
    StreamCapture capture;
    CHECK(show->Run(ctx, options) == 0);
    CHECK(mock.read_calls == 1);
    CHECK(mock.last_read_code == "MSG_UNREAD");
    const std::string output = capture.out.str();
    CHECK(output.find("MSG_UNREAD") != std::string::npos);
    CHECK(output.find("已读") != std::string::npos);
    CHECK(output.find("未读") == std::string::npos);
    CHECK(output.find("警告:") == std::string::npos);
  }

  // 4. Already-read message -> does not call ReadMessage again, shows 已读, exit 0.
  {
    CommandOptions options;
    options.positional_args = {"MSG_READ"};
    StreamCapture capture;
    CHECK(show->Run(ctx, options) == 0);
    CHECK(mock.read_calls == 1);
    const std::string output = capture.out.str();
    CHECK(output.find("MSG_READ") != std::string::npos);
    CHECK(output.find("已读") != std::string::npos);
    CHECK(output.find("警告:") == std::string::npos);
  }

  // 5. Unread message + ReadMessage fails -> still displays detail as 未读 + warning, exit 0.
  {
    mock.fail_read = true;
    mock.fail_read_error = "network timeout";
    CommandOptions options;
    options.positional_args = {"MSG_FAIL"};
    StreamCapture capture;
    CHECK(show->Run(ctx, options) == 0);
    CHECK(mock.read_calls == 2);
    CHECK(mock.last_read_code == "MSG_FAIL");
    const std::string output = capture.out.str();
    CHECK(output.find("MSG_FAIL") != std::string::npos);
    CHECK(output.find("未读") != std::string::npos);
    CHECK(output.find("警告: 自动标记已读失败: network timeout") != std::string::npos);
  }

  server->Shutdown();
  std::cout << "message_command_contract passed" << std::endl;
  return 0;
}
