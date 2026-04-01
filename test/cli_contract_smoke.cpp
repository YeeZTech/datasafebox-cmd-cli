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

#include "cli/audit_commands.h"
#include "cli/command_parser.h"
#include "cli/instance_commands.h"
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

CommandParser MakeParser(const std::vector<std::string>& args) {
  std::vector<std::string> storage = args;
  std::vector<char*> argv;
  argv.reserve(storage.size());
  for (auto& arg : storage) {
    argv.push_back(arg.empty() ? const_cast<char*>("") : &arg[0]);
  }
  return CommandParser(static_cast<int>(argv.size()), argv.data());
}

struct ScopedOutputCapture {
  ScopedOutputCapture() : old(std::cout.rdbuf(stream.rdbuf())) {}
  ~ScopedOutputCapture() { std::cout.rdbuf(old); }

  std::string str() const { return stream.str(); }

  std::ostringstream stream;
  std::streambuf* old;
};

struct ScopedInputCapture {
  explicit ScopedInputCapture(const std::string& input) : stream(input), old(std::cin.rdbuf()) {
    std::cin.rdbuf(stream.rdbuf());
  }

  ~ScopedInputCapture() { std::cin.rdbuf(old); }

  std::istringstream stream;
  std::streambuf* old;
};

struct SmokeFixture {
  SmokeFixture() {
    char templ[] = "/tmp/dv-cli-contract-XXXXXX";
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

struct ScopedDeleteFormatHooks {
  explicit ScopedDeleteFormatHooks(const instance_commands::internal::DeleteFormatHooks& hooks) {
    instance_commands::internal::SetDeleteFormatHooksForTest(hooks);
  }

  ~ScopedDeleteFormatHooks() { instance_commands::internal::ResetDeleteFormatHooksForTest(); }
};

User MakeUser(const std::string& auth_user_id, const std::string& token) {
  User user;
  user.username = "tester";
  user.auth_user_id = auth_user_id;
  user.auth_user_name = "Tester";
  user.token = token;
  return user;
}

DomainInstance MakeDeleteInstance(const std::string& instance_code, const std::string& creator,
                                  const std::string& disk_partition,
                                  const std::string& instance_name) {
  DomainInstance instance;
  instance.instance_code = instance_code;
  instance.domain_code = "domain-smoke";
  instance.status = "已授权";
  instance.name = instance_name;
  instance.creator = creator;
  instance.disk_partition = disk_partition;
  instance.created_at = "2026-03-31T00:00:00.000+00:00";
  return instance;
}

bool SeedDeleteFixture(const std::string& auth_user_id, const std::string& token,
                       const DomainInstance& instance) {
  Database& db = Database::GetInstance();
  db.Close();
  if (!db.SaveSession(auth_user_id) || !db.Open()) {
    return false;
  }

  DomainInstance local_instance = instance;
  return db.UpsertUserByAuthUserId(MakeUser(auth_user_id, token)) &&
         db.SaveDomainInstance(local_instance);
}

bool SeedAuditListFixture(const std::string& auth_user_id, const std::string& token) {
  Database& db = Database::GetInstance();
  db.Close();
  if (!db.SaveSession(auth_user_id) || !db.Open()) {
    return false;
  }
  return db.UpsertUserByAuthUserId(MakeUser(auth_user_id, token));
}

std::string CaptureDeleteOutput(const CommandOptions& options, const std::string& input, int* rc) {
  ScopedInputCapture scoped_input(input);
  ScopedOutputCapture scoped_output;
  const int result = instance_commands::DeleteInstance(options);
  if (rc) {
    *rc = result;
  }
  return scoped_output.str();
}

std::string CaptureAuditListOutput(const CommandOptions& options, int* rc) {
  ScopedOutputCapture scoped_output;
  const int result = audit_commands::List(options);
  if (rc) {
    *rc = result;
  }
  return scoped_output.str();
}

}  // namespace

int main() {
  MiniHttpServer server(
      {{200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       {200,
        "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[{\"domainCode\":\"domain-audit\","
        "\"domainName\":\"AuditDomain\",\"domainPubKey\":\"pub-audit\",\"domainPriKey\":"
        "\"vault:pri-audit\",\"domainStatus\":1,\"auditCount\":2}]}"},
       {200,
        "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[{\"instanceCode\":\"inst-apply\","
        "\"instanceName\":\"apply-instance\",\"authUserId\":\"applicant-apply\","
        "\"authUserName\":\"bob\",\"userDisplayName\":\"Bob\",\"instanceStatus\":3,"
        "\"volumnSize\":2048,\"createTime\":\"2026-04-01T12:10:00.000+08:00\"}]}"},
       {200,
        "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[{\"instanceCode\":\"inst-pending\","
        "\"instanceName\":\"pending-instance\",\"domainCode\":\"domain-audit\","
        "\"domainName\":\"AuditDomain\",\"authUserId\":\"applicant-instance\","
        "\"authUserName\":\"alice\",\"userDisplayName\":\"Alice\",\"instanceStatus\":0,"
        "\"createTime\":\"2026-04-01T12:13:30.000+08:00\"}]}"},
       {200,
        "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[{\"applyCode\":\"apply-whitelist\","
        "\"instanceCode\":\"inst-apply\",\"instanceName\":\"apply-instance\","
        "\"authUserId\":\"applicant-apply\",\"authUserName\":\"bob\","
        "\"userDisplayName\":\"Bob\",\"fileCode\":\"file-whitelist\","
        "\"fileName\":\"pending-app\",\"fileSize\":1024,\"isApproved\":0,"
        "\"applyTime\":\"2026-04-01T12:11:45.000+08:00\"}]}"},
       {200,
        "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[{\"applyCode\":\"apply-export\","
        "\"instanceCode\":\"inst-apply\",\"instanceName\":\"apply-instance\","
        "\"authUserId\":\"applicant-apply\",\"authUserName\":\"bob\","
        "\"userDisplayName\":\"Bob\",\"fileCode\":\"file-export\",\"fileName\":\"report.csv\","
        "\"fileSize\":2048,\"isApproved\":0,"
        "\"applyTime\":\"2026-04-01T12:13:01.000+08:00\"}]}"}});
  CHECK_OR_FAIL(server.ok(), "mini http server should start");
  CHECK_OR_FAIL(setenv("DV_TEST_DOMAIN_MGR_SERVICE_URL", server.BaseUrl().c_str(), 1) == 0,
                "should set DV_TEST_DOMAIN_MGR_SERVICE_URL");

  {
    CommandParser parser =
        MakeParser({"dv", "message", "list", "--no-color", "--debug", "-q", "--force",
                    "--format=json", "--page", "2", "--filter", "unread"});
    const CommandOptions& options = parser.GetOptions();
    CHECK_OR_FAIL(parser.GetCommandGroup() == "message", "command group parse failed");
    CHECK_OR_FAIL(parser.GetAction() == "list", "action parse failed");
    CHECK_OR_FAIL(options.no_color, "postfix --no-color should set the flag");
    CHECK_OR_FAIL(options.debug, "postfix --debug should set the flag");
    CHECK_OR_FAIL(options.quiet, "postfix --quiet should set the flag");
    CHECK_OR_FAIL(options.force, "postfix --force should set the flag");
    CHECK_OR_FAIL(options.format == "json", "postfix --format should update format");
    CHECK_OR_FAIL(options.GetOption("page") == "2", "page option missing");
    CHECK_OR_FAIL(options.GetOption("filter") == "unread", "filter option missing");
  }

  {
    CommandParser parser =
        MakeParser({"dv", "--format=table", "--debug", "message", "list", "--unknown", "value"});
    const CommandOptions& options = parser.GetOptions();
    CHECK_OR_FAIL(parser.GetCommandGroup() == "message", "prefix command group parse failed");
    CHECK_OR_FAIL(parser.GetAction() == "list", "prefix action parse failed");
    CHECK_OR_FAIL(options.debug, "prefix --debug should set the flag");
    CHECK_OR_FAIL(options.format == "table", "prefix --format=value should set format");
    CHECK_OR_FAIL(options.GetOption("unknown") == "value", "unknown option should be preserved");
  }

  {
    CommandOptions options;
    options.options["page"] = "abc";
    const int rc = message_commands::List(options);
    CHECK_OR_FAIL(rc == 2, "invalid page should return argument error");
  }

  {
    CommandOptions options;
    options.options["size"] = "0";
    const int rc = message_commands::List(options);
    CHECK_OR_FAIL(rc == 2, "non-positive size should return argument error");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedDeleteFixture("user-delete-force", "token-delete-force",
                                    MakeDeleteInstance("inst-force", "user-delete-force",
                                                       "/mnt/delete-force", "删除测试 force")),
                  "force delete fixture should seed");

    int resolve_calls = 0;
    int unmount_calls = 0;
    int format_calls = 0;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string& instance_disk_path,
                                      instance_commands::internal::DeleteFormatTarget& target,
                                      std::string& error) {
      ++resolve_calls;
      error.clear();
      target.resolved_path = instance_disk_path;
      target.mount_point = "/mnt/delete-force";
      target.mount_source = "/dev/mock-force";
      target.device_path = "/dev/mock-force";
      return true;
    };
    hooks.unmount_mount_point = [&](const std::string&, std::string& error) {
      ++unmount_calls;
      error.clear();
      return true;
    };
    hooks.format_device_ext4 = [&](const std::string&, std::string& error) {
      ++format_calls;
      error.clear();
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-force");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "/dev/not-match\n", &rc);

    CHECK_OR_FAIL(rc == 0, "force delete mismatch should cancel cleanly");
    CHECK_OR_FAIL(resolve_calls == 1, "force delete mismatch should resolve format target");
    CHECK_OR_FAIL(unmount_calls == 0, "force delete mismatch should not unmount");
    CHECK_OR_FAIL(format_calls == 0, "force delete mismatch should not format");
    CHECK_OR_FAIL(output.find("操作已取消。") != std::string::npos,
                  "force delete mismatch should print cancellation");
    CHECK_OR_FAIL(output.find("/dev/mock-force") != std::string::npos,
                  "force delete mismatch should show device path");
    CHECK_OR_FAIL(output.find("确认删除实例") == std::string::npos,
                  "force delete should skip normal delete confirmation");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedDeleteFixture("user-delete-success", "token-delete-success",
                                    MakeDeleteInstance("inst-success", "user-delete-success",
                                                       "/mnt/delete-success", "删除测试 success")),
                  "success delete fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string& instance_disk_path,
                                      instance_commands::internal::DeleteFormatTarget& target,
                                      std::string& error) {
      error.clear();
      target.resolved_path = instance_disk_path;
      target.mount_point = "/mnt/delete-success";
      target.mount_source = "/dev/mock-success";
      target.device_path = "/dev/mock-success";
      return true;
    };
    hooks.unmount_mount_point = [&](const std::string& mount_point, std::string& error) {
      error.clear();
      calls.push_back("umount:" + mount_point);
      return true;
    };
    hooks.format_device_ext4 = [&](const std::string& device_path, std::string& error) {
      error.clear();
      calls.push_back("mkfs:" + device_path);
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-success");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "y\n/dev/mock-success\n", &rc);

    CHECK_OR_FAIL(rc == 0, "successful delete should return 0");
    CHECK_OR_FAIL(calls.size() == 2, "successful delete should unmount then format");
    CHECK_OR_FAIL(calls[0] == "umount:/mnt/delete-success",
                  "successful delete should unmount expected mount point");
    CHECK_OR_FAIL(calls[1] == "mkfs:/dev/mock-success",
                  "successful delete should format expected device");
    CHECK_OR_FAIL(output.find("确认删除实例 \"删除测试 success\"？") != std::string::npos,
                  "successful delete should prompt for normal confirmation");
    CHECK_OR_FAIL(output.find("请输入以下设备路径以确认格式化") != std::string::npos,
                  "successful delete should prompt for device path confirmation");
    CHECK_OR_FAIL(
        output.find("已删除，设备 \"/dev/mock-success\" 已格式化为 ext4。") != std::string::npos,
        "successful delete should report formatted device");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after delete");
    CHECK_OR_FAIL(!db.GetDomainInstance("inst-success"),
                  "successful delete should remove instance from local database");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedAuditListFixture("domain-owner", "token-audit-list"),
                  "audit list fixture should seed");

    CommandOptions options;
    int rc = 0;
    const std::string output = CaptureAuditListOutput(options, &rc);

    CHECK_OR_FAIL(rc == 0, "audit list should succeed without prior domain cache");
    CHECK_OR_FAIL(output.find("inst-pending") != std::string::npos,
                  "audit list should show pending instance from remote audit API");
    CHECK_OR_FAIL(output.find("apply-whitelist") != std::string::npos,
                  "audit list should show whitelist apply code");
    CHECK_OR_FAIL(output.find("pending-app") != std::string::npos,
                  "audit list should show whitelist file summary");
    CHECK_OR_FAIL(output.find("apply-export") != std::string::npos,
                  "audit list should show export apply code");
    CHECK_OR_FAIL(output.find("report.csv") != std::string::npos,
                  "audit list should show export file name");
    CHECK_OR_FAIL(output.find("保存本地实例缓存失败") == std::string::npos,
                  "audit list should not abort on missing local cache");
    CHECK_OR_FAIL(output.find("缺少所属安全域编号") == std::string::npos,
                  "audit list should not skip applies because instance domain code is missing");
    CHECK_OR_FAIL(output.find("获取实例详情失败") == std::string::npos,
                  "audit list happy path should not require instance detail hydration");

    const auto& requests = server.requests();
    CHECK_OR_FAIL(requests.size() == 6, "cli contract smoke should issue expected remote requests");
    CHECK_OR_FAIL(requests[0].target == "/api/instance/delete",
                  "successful delete should hit instance delete API");
    CHECK_OR_FAIL(requests[1].target == "/api/domain/list",
                  "audit list should preload creator domains first");
    CHECK_OR_FAIL(requests[2].target == "/api/instance/list" &&
                      requests[2].body.find("\"domainCode\":\"domain-audit\"") != std::string::npos,
                  "audit list should preload instances for each creator domain");
    CHECK_OR_FAIL(requests[3].target == "/api/instance/listAudit",
                  "audit list should fetch pending instance audits");
    CHECK_OR_FAIL(requests[4].target == "/api/instanceApply/listAudit" &&
                      requests[4].body.find("\"applyType\":1") != std::string::npos,
                  "audit list should fetch whitelist audits");
    CHECK_OR_FAIL(requests[5].target == "/api/instanceApply/listAudit" &&
                      requests[5].body.find("\"applyType\":2") != std::string::npos,
                  "audit list should fetch export audits");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should stay available after audit list");
    CHECK_OR_FAIL(db.GetDomain("domain-audit") != nullptr,
                  "audit list should cache creator domain");
    auto cached_apply_instance = db.GetDomainInstance("inst-apply");
    CHECK_OR_FAIL(cached_apply_instance != nullptr,
                  "audit list should cache apply instance from creator domain preload");
    CHECK_OR_FAIL(cached_apply_instance->domain_code == "domain-audit",
                  "audit list should backfill apply instance domain code from creator domain");
    CHECK_OR_FAIL(db.GetAuditByApplyCode("apply-whitelist") != nullptr,
                  "audit list should persist whitelist audit");
    CHECK_OR_FAIL(db.GetAuditByApplyCode("apply-export") != nullptr,
                  "audit list should persist export audit");
  }

  return 0;
}
