#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "cli/message_commands.h"
#include "db/database.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

struct PlannedResponse {
  int status_code = 200;
  std::string body;
  std::string content_type = "application/json";
};

struct CapturedRequest {
  std::string method;
  std::string target;
  std::string body;
  std::map<std::string, std::string> headers;
};

std::string ToLower(const std::string& value) {
  std::string out = value;
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return out;
}

std::string Trim(const std::string& value) {
  size_t start = value.find_first_not_of(" \t\r\n");
  if (start == std::string::npos) {
    return "";
  }
  size_t end = value.find_last_not_of(" \t\r\n");
  return value.substr(start, end - start + 1);
}

class MiniHttpServer {
 public:
  explicit MiniHttpServer(std::vector<PlannedResponse> responses)
      : responses_(std::move(responses)) {
    listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
      return;
    }

    int reuse = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listen_fd_, 8) != 0) {
      close(listen_fd_);
      listen_fd_ = -1;
      return;
    }

    socklen_t addr_len = sizeof(addr);
    if (getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &addr_len) != 0) {
      close(listen_fd_);
      listen_fd_ = -1;
      return;
    }
    port_ = ntohs(addr.sin_port);
    thread_ = std::thread([this]() { Serve(); });
  }

  ~MiniHttpServer() {
    if (listen_fd_ >= 0) {
      shutdown(listen_fd_, SHUT_RDWR);
      close(listen_fd_);
    }
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  bool ok() const { return listen_fd_ >= 0 && port_ > 0; }
  std::string BaseUrl() const { return "http://127.0.0.1:" + std::to_string(port_); }
  const std::vector<CapturedRequest>& requests() const { return requests_; }

 private:
  void Serve() {
    for (size_t i = 0; i < responses_.size(); ++i) {
      sockaddr_in client_addr{};
      socklen_t client_len = sizeof(client_addr);
      int client_fd = accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
      if (client_fd < 0) {
        return;
      }
      requests_.push_back(ReadRequest(client_fd));
      WriteResponse(client_fd, responses_[i]);
      shutdown(client_fd, SHUT_RDWR);
      close(client_fd);
    }
  }

  CapturedRequest ReadRequest(int client_fd) {
    CapturedRequest request;
    std::string raw;
    char buffer[1024];
    while (raw.find("\r\n\r\n") == std::string::npos) {
      const ssize_t read_count = recv(client_fd, buffer, sizeof(buffer), 0);
      if (read_count <= 0) {
        return request;
      }
      raw.append(buffer, static_cast<size_t>(read_count));
    }

    const size_t header_end = raw.find("\r\n\r\n");
    std::string header_block = raw.substr(0, header_end);
    std::string body = raw.substr(header_end + 4);

    std::istringstream stream(header_block);
    std::string line;
    if (std::getline(stream, line)) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      std::istringstream request_line(line);
      request_line >> request.method >> request.target;
    }

    size_t content_length = 0;
    while (std::getline(stream, line)) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      const size_t colon = line.find(':');
      if (colon == std::string::npos) {
        continue;
      }
      const std::string key = ToLower(Trim(line.substr(0, colon)));
      const std::string value = Trim(line.substr(colon + 1));
      request.headers[key] = value;
      if (key == "content-length") {
        content_length = static_cast<size_t>(std::strtoul(value.c_str(), nullptr, 10));
      }
    }

    while (body.size() < content_length) {
      const ssize_t read_count = recv(client_fd, buffer, sizeof(buffer), 0);
      if (read_count <= 0) {
        break;
      }
      body.append(buffer, static_cast<size_t>(read_count));
    }
    request.body = body;
    return request;
  }

  void WriteResponse(int client_fd, const PlannedResponse& response) {
    std::ostringstream stream;
    stream << "HTTP/1.1 " << response.status_code << " OK\r\n";
    stream << "Content-Type: " << response.content_type << "\r\n";
    stream << "Content-Length: " << response.body.size() << "\r\n";
    stream << "Connection: close\r\n\r\n";
    stream << response.body;
    const std::string payload = stream.str();
    send(client_fd, payload.data(), payload.size(), 0);
  }

  int listen_fd_ = -1;
  int port_ = 0;
  std::thread thread_;
  std::vector<PlannedResponse> responses_;
  std::vector<CapturedRequest> requests_;
};

struct ScopedOutputCapture {
  ScopedOutputCapture() : old(std::cout.rdbuf(stream.rdbuf())) {}
  ~ScopedOutputCapture() { std::cout.rdbuf(old); }

  std::string str() const { return stream.str(); }

  std::ostringstream stream;
  std::streambuf* old;
};

struct SmokeFixture {
  SmokeFixture() {
    char templ[] = "/tmp/dv-message-list-XXXXXX";
    char* created = mkdtemp(templ);
    if (!created) {
      return;
    }
    home = created;
    ready = setenv("HOME", home.c_str(), 1) == 0;
  }

  ~SmokeFixture() {
    Database::GetInstance().Close();
    if (!home.empty()) {
      std::error_code error;
      std::filesystem::remove_all(home, error);
    }
  }

  std::string home;
  bool ready = false;
};

User MakeUser() {
  User user;
  user.username = "tester";
  user.password = "pw";
  user.auth_user_id = "user-message-smoke";
  user.auth_user_name = "tester";
  user.token = "token-message-smoke";
  return user;
}

Message MakeLocalMessage(const std::string& recipient, int index) {
  Message message;
  message.recipient = recipient;
  message.message_code = "local-stale-" + std::to_string(index);
  message.content = "local stale content " + std::to_string(index);
  message.read = (index % 2 == 0);
  message.created_at = std::string("2026-03-01T00:00:") + (index < 10 ? "0" : "") +
                       std::to_string(index) + ".000+08:00";
  message.extra_info = "{\"kind\":\"local\"}";
  return message;
}

DomainInstance MakeLocalInstance(const std::string& creator, const std::string& instance_code,
                                 const std::string& instance_name, const std::string& status) {
  DomainInstance instance;
  instance.instance_code = instance_code;
  instance.domain_code = "domain-message-smoke";
  instance.status = status;
  instance.name = instance_name;
  instance.creator = creator;
  instance.disk_partition = "/mnt/" + instance_code;
  instance.created_at = "2026-03-26T17:59:59.000+08:00";
  instance.volume_id = "vol-" + instance_code;
  instance.volume_size = 1024;
  return instance;
}

size_t CountOccurrences(const std::string& text, const std::string& needle) {
  if (needle.empty()) {
    return 0;
  }

  size_t count = 0;
  size_t pos = 0;
  while ((pos = text.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

CommandOptions MakeListOptions(const std::string& filter, const std::string& format = "table") {
  CommandOptions options;
  options.options["page"] = "1";
  options.options["size"] = "10";
  options.options["filter"] = filter;
  options.format = format;
  return options;
}

std::string CaptureListOutput(const CommandOptions& options, int* rc_out) {
  ScopedOutputCapture capture;
  int rc = message_commands::List(options);
  if (rc_out) {
    *rc_out = rc;
  }
  return capture.str();
}

std::string CaptureShowOutput(const CommandOptions& options, int* rc_out) {
  ScopedOutputCapture capture;
  int rc = message_commands::Show(options);
  if (rc_out) {
    *rc_out = rc;
  }
  return capture.str();
}

}  // namespace

int main() {
  CHECK_OR_FAIL(setenv("DV_TEST_SENTRY_DSN", "", 1) == 0,
                "failed to disable sentry by default for message list smoke");

  SmokeFixture fixture;
  CHECK_OR_FAIL(fixture.ready, "failed to prepare HOME");

  std::vector<PlannedResponse> responses = {
      {200,
       "{\"resultCode\":200,\"data\":["
       "{\"messageCode\":\"backend-page1-1\",\"message\":\"backend page1 row 1\","
       "\"isRead\":1,\"createTime\":\"2026-03-26T18:24:49.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\"}\"},"
       "{\"messageCode\":\"backend-page1-2\","
       "\"message\":"
       "\"您的实例化安全域申请“开发实例1”已被“审核员甲”审核通过，可在安全域实例详情中进行查看。\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:24:48.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\",\\\"event\\\":\\\"MSG_CREATE_INSTANCE_PASS\\\"}"
       "\"},"
       "{\"messageCode\":\"backend-page1-3\",\"message\":\"backend page1 row 3\","
       "\"isRead\":1,\"createTime\":\"2026-03-26T18:24:47.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\"}\"},"
       "{\"messageCode\":\"backend-page1-4\","
       "\"message\":"
       "\"您的实例化安全域申请“开发实例1”已被“审核员乙”审核通过，可在安全域实例详情中进行查看。\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:24:46.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\",\\\"event\\\":\\\"MSG_CREATE_INSTANCE_PASS\\\"}"
       "\"},"
       "{\"messageCode\":\"backend-page1-5\",\"message\":\"backend page1 row 5\","
       "\"isRead\":1,\"createTime\":\"2026-03-26T18:24:45.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\"}\"},"
       "{\"messageCode\":\"backend-page1-6\","
       "\"message\":"
       "\"您的实例化安全域申请“开发实例2”已被“审核员丙”审核通过，可在安全域实例详情中进行查看。\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:24:44.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\"}\"},"
       "{\"messageCode\":\"backend-page1-7\","
       "\"message\":"
       "\"您的实例化安全域申请“运行中实例”已被“审核员丁”审核通过，可在安全域实例详情中进行查看。\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:24:43.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\",\\\"event\\\":\\\"MSG_CREATE_INSTANCE_PASS\\\"}"
       "\"},"
       "{\"messageCode\":\"backend-page1-8\","
       "\"message\":"
       "\"您的实例化安全域申请“已读实例”已被“审核员戊”审核通过，可在安全域实例详情中进行查看。\","
       "\"isRead\":1,\"createTime\":\"2026-03-26T18:24:42.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\"}\"},"
       "{\"messageCode\":\"backend-page1-9\","
       "\"message\":\"审核通过但没有标准实例名称提取格式\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:24:41.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\",\\\"event\\\":\\\"MSG_CREATE_INSTANCE_PASS\\\"}"
       "\"},"
       "{\"messageCode\":\"backend-page1-10\","
       "\"message\":"
       "\"您的实例化安全域申请“歧义实例”已被“审核员庚”审核通过，可在安全域实例详情中进行查看。\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:24:40.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\",\\\"event\\\":\\\"MSG_CREATE_INSTANCE_PASS\\\"}"
       "\"}"
       "],\"page\":{\"pageNo\":1,\"pageSize\":10,\"count\":23,\"totalPage\":3}}"},
      {200,
       "{\"resultCode\":200,\"data\":["
       "{\"messageCode\":\"backend-unread-1\","
       "\"message\":"
       "\"您的实例化安全域申请“Json实例”已被“审核员己”审核通过，可在安全域实例详情中进行查看。\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T19:00:00.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\",\\\"event\\\":\\\"MSG_CREATE_INSTANCE_PASS\\\"}"
       "\"},"
       "{\"messageCode\":\"backend-unread-2\",\"message\":\"backend unread row 2\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:59:59.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\"}\"}"
       ",{\"messageCode\":\"backend-unread-3\","
       "\"message\":"
       "\"您的实例化安全域申请“Json已授权实例”已被“审核员辛”审核通过，可在安全域实例详情中进行查看"
       "。\","
       "\"isRead\":0,\"createTime\":\"2026-03-26T18:59:58.000+08:00\","
       "\"extInfo\":\"{\\\"kind\\\":\\\"backend\\\",\\\"event\\\":\\\"MSG_CREATE_INSTANCE_PASS\\\"}"
       "\"}"
       "],\"page\":{\"pageNo\":1,\"pageSize\":10,\"count\":3,\"totalPage\":1}}"},
      {200,
       "{\"resultCode\":200,\"data\":[],\"page\":{\"pageNo\":1,\"pageSize\":10,\"count\":0,"
       "\"totalPage\":0}}"}};

  MiniHttpServer server(std::move(responses));
  CHECK_OR_FAIL(server.ok(), "failed to start local HTTP server");
  CHECK_OR_FAIL(setenv("DV_TEST_DOMAIN_MGR_SERVICE_URL", server.BaseUrl().c_str(), 1) == 0,
                "failed to set DV_TEST_DOMAIN_MGR_SERVICE_URL");

  Database& db = Database::GetInstance();
  CHECK_OR_FAIL(db.OpenForAuthUserId(MakeUser().auth_user_id), "failed to open session database");
  User user = MakeUser();
  CHECK_OR_FAIL(db.UpsertUserByAuthUserId(user), "failed to seed current user");
  CHECK_OR_FAIL(db.SaveSession(user.auth_user_id), "failed to save session");
  DomainInstance pending_instance =
      MakeLocalInstance(user.auth_user_id, "inst-local-pending", "开发实例1", "已授权");
  CHECK_OR_FAIL(db.SaveDomainInstance(pending_instance), "failed to seed pending instance");
  DomainInstance running_instance =
      MakeLocalInstance(user.auth_user_id, "inst-local-running", "运行中实例", "运行中");
  CHECK_OR_FAIL(db.SaveDomainInstance(running_instance), "failed to seed running instance");
  DomainInstance json_pending_instance =
      MakeLocalInstance(user.auth_user_id, "inst-local-json-pending", "Json已授权实例", "已授权");
  CHECK_OR_FAIL(db.SaveDomainInstance(json_pending_instance),
                "failed to seed json pending instance");
  DomainInstance ambiguous_instance_a =
      MakeLocalInstance(user.auth_user_id, "inst-local-ambiguous-a", "歧义实例", "已授权");
  DomainInstance ambiguous_instance_b =
      MakeLocalInstance(user.auth_user_id, "inst-local-ambiguous-b", "歧义实例", "待审核");
  CHECK_OR_FAIL(db.SaveDomainInstance(ambiguous_instance_a),
                "failed to seed first ambiguous instance");
  CHECK_OR_FAIL(db.SaveDomainInstance(ambiguous_instance_b),
                "failed to seed second ambiguous instance");
  for (int i = 1; i <= 20; ++i) {
    CHECK_OR_FAIL(db.AddMessage(MakeLocalMessage(user.auth_user_id, i)),
                  "failed to seed stale local messages");
  }
  db.Close();

  int rc = 0;
  std::string output = CaptureListOutput(MakeListOptions("all"), &rc);
  CHECK_OR_FAIL(rc == 0, "message list should succeed");
  CHECK_OR_FAIL(output.find("消息列表 (共 23 条)") != std::string::npos,
                "table output should use backend total count");
  CHECK_OR_FAIL(output.find("页码: 1/3") != std::string::npos,
                "table output should use backend total pages");
  CHECK_OR_FAIL(output.find("backend-page1-1") != std::string::npos,
                "table output should include backend page rows");
  CHECK_OR_FAIL(output.find("backend-page1-10") != std::string::npos,
                "table output should include last row from backend page");
  CHECK_OR_FAIL(output.find("local-stale-1") == std::string::npos,
                "table output should not render stale local rows");
  CHECK_OR_FAIL(output.find("“dv instance start 开发实例1”") != std::string::npos,
                "table output should print start hint for matching unread approval message");
  CHECK_OR_FAIL(output.find("“dv instance start 开发实例2”") == std::string::npos,
                "table output should not print start hint for missing local instances");
  CHECK_OR_FAIL(output.find("“dv instance start 歧义实例”") == std::string::npos,
                "table output should not print start hint for ambiguous local instance names");
  CHECK_OR_FAIL(output.find("“dv instance start 运行中实例”") == std::string::npos,
                "table output should not print start hint for running instances");
  CHECK_OR_FAIL(output.find("“dv instance start 已读实例”") == std::string::npos,
                "table output should not print start hint for read messages");
  CHECK_OR_FAIL(CountOccurrences(output, "“dv instance start 开发实例1”") == 1,
                "table output should deduplicate repeated messages for the same instance");

  output = CaptureListOutput(MakeListOptions("unread", "json"), &rc);
  CHECK_OR_FAIL(rc == 0, "unread message list should succeed");
  CHECK_OR_FAIL(output.find("未读消息 (共 3 条)") != std::string::npos,
                "unread output should use backend total count");
  CHECK_OR_FAIL(output.find("页码: 1/1") != std::string::npos,
                "unread output should use backend total pages");
  CHECK_OR_FAIL(output.find("backend-unread-1") != std::string::npos,
                "unread output should include backend unread rows");
  CHECK_OR_FAIL(output.find("local-stale-2") == std::string::npos,
                "unread output should not render stale local rows");
  CHECK_OR_FAIL(output.find("“dv instance start Json实例”") == std::string::npos,
                "json output should not print start hint for missing local instances");
  CHECK_OR_FAIL(output.find("“dv instance start Json已授权实例”") != std::string::npos,
                "json output should append start hint for locally cached pending instances");
  CHECK_OR_FAIL(output.find("页码: 1/1") < output.find("“dv instance start Json已授权实例”"),
                "json output should print start hint after the page footer");

  output = CaptureListOutput(MakeListOptions("unread"), &rc);
  CHECK_OR_FAIL(rc == 0, "empty unread message list should succeed");
  CHECK_OR_FAIL(output.find("暂无消息。") != std::string::npos,
                "empty response should print empty-state text");
  CHECK_OR_FAIL(output.find("页码:") == std::string::npos,
                "empty response should not print page footer");
  CHECK_OR_FAIL(output.find("消息列表中包含已授权但未启动的安全域实例") == std::string::npos,
                "empty response should not print any start hint");

  CHECK_OR_FAIL(server.requests().size() == 3, "server should capture all list requests");
  CHECK_OR_FAIL(server.requests()[0].target == "/api/message/list",
                "message list should call the expected endpoint");
  CHECK_OR_FAIL(server.requests()[1].body.find("\"isRead\":0") != std::string::npos,
                "unread list should send isRead filter");

  CHECK_OR_FAIL(db.Open(), "failed to reopen current session database");
  CHECK_OR_FAIL(db.GetMessageByCode(user.auth_user_id, "backend-page1-1") != nullptr,
                "backend page rows should still be cached locally");
  CHECK_OR_FAIL(db.GetMessageByCode(user.auth_user_id, "backend-unread-1") != nullptr,
                "backend unread rows should still be cached locally");

  Message detail_message;
  detail_message.recipient = user.auth_user_id;
  detail_message.message_code = "msg-show-forwarded-key";
  detail_message.content =
      "您的实例化安全域申请“开发实例1”已被“审核员甲”审核通过，可在安全域实例详情中进行查看。";
  detail_message.read = true;
  detail_message.created_at = "2026-03-26T20:00:00.000+08:00";
  detail_message.extra_info =
      "{\"event\":\"MSG_CREATE_INSTANCE_PASS\",\"encryptedDomainPriKey\":\"ciphertext-demo\"}";
  CHECK_OR_FAIL(db.AddMessage(detail_message), "failed to seed show-detail message");

  CommandOptions show_options;
  show_options.positional_args.push_back("msg-show-forwarded-key");
  output = CaptureShowOutput(show_options, &rc);
  CHECK_OR_FAIL(rc == 0, "message show should succeed");
  CHECK_OR_FAIL(output.find("消息详情") != std::string::npos,
                "message show should render detail header");
  CHECK_OR_FAIL(output.find("MSG_CREATE_INSTANCE_PASS") != std::string::npos,
                "message show should still render event");
  CHECK_OR_FAIL(output.find("转发私钥") == std::string::npos,
                "message show should no longer render forwarded key label");
  CHECK_OR_FAIL(output.find("ciphertext-demo") == std::string::npos,
                "message show should no longer render forwarded key value");

  CHECK_OR_FAIL(server.requests().size() == 3,
                "read-only message show should not add backend requests");

  return 0;
}
