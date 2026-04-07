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

#include "cli/instance_commands.h"
#include "cli/message_commands.h"
#include "crypto/encrypt_utils.h"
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

std::string JsonEscape(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (char ch : value) {
    if (ch == '\\' || ch == '"') {
      out.push_back('\\');
    }
    out.push_back(ch);
  }
  return out;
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
    char templ[] = "/tmp/dv-message-auto-submit-XXXXXX";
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

struct ScopedSubmitHooks {
  explicit ScopedSubmitHooks(const instance_commands::internal::SubmitHooks& hooks) {
    instance_commands::internal::SetSubmitHooksForTest(hooks);
  }

  ~ScopedSubmitHooks() { instance_commands::internal::ResetSubmitHooksForTest(); }
};

struct MessageRow {
  std::string message_code;
  std::string content;
  bool read = false;
  std::string created_at;
  std::string extra_info;
};

struct ApplyFileRow {
  std::string file_code;
  std::string file_name;
  std::string file_path;
  std::string file_hash;
  long long file_size = 0;
  int is_master = -1;
  int is_approved = 0;
  std::string approve_sign;
};

User MakeUser(const std::string& auth_user_id, const std::string& token) {
  User user;
  user.username = auth_user_id;
  user.password = "pw";
  user.auth_user_id = auth_user_id;
  user.auth_user_name = auth_user_id;
  user.token = token;
  return user;
}

Domain MakeDomain(const std::string& domain_code, const std::string& creator,
                  const std::string& public_key) {
  Domain domain;
  domain.domain_code = domain_code;
  domain.name = "domain-" + domain_code;
  domain.creator = creator;
  domain.status = "运行中";
  domain.payer = "创建者";
  domain.public_key = public_key;
  domain.created_at = "2026-04-03T10:00:00.000+08:00";
  domain.updated_at = "2026-04-03T10:00:00.000+08:00";
  return domain;
}

DomainInstance MakeInstance(const std::string& instance_code, const std::string& domain_code,
                            const std::string& creator, const std::string& name,
                            const std::string& extra = "", const std::string& status = "运行中") {
  DomainInstance instance;
  instance.instance_code = instance_code;
  instance.domain_code = domain_code;
  instance.status = status;
  instance.name = name;
  instance.creator = creator;
  instance.disk_partition = "/mnt/" + instance_code;
  instance.created_at = "2026-04-03T10:00:00.000+08:00";
  instance.extra = extra;
  return instance;
}

Message MakeMessage(const std::string& recipient, const std::string& message_code,
                    const std::string& content, bool read, const std::string& created_at,
                    const std::string& extra_info) {
  Message message;
  message.recipient = recipient;
  message.message_code = message_code;
  message.content = content;
  message.read = read;
  message.created_at = created_at;
  message.extra_info = extra_info;
  return message;
}

std::string BuildApproveSignOrDie(const std::string& private_key, const std::string& file_hash) {
  std::string approve_sign;
  std::string error;
  bool ok = encrypt_utils::BuildApproveSign(private_key, file_hash, approve_sign, error);
  if (!ok) {
    std::cerr << "failed to build approve sign";
    if (!error.empty()) {
      std::cerr << ": " << error;
    }
    std::cerr << std::endl;
    std::exit(1);
  }
  return approve_sign;
}

bool SeedUserSession(const User& user) {
  Database& db = Database::GetInstance();
  return db.OpenForAuthUserId(user.auth_user_id) && db.UpsertUserByAuthUserId(user) &&
         db.SaveSession(user.auth_user_id);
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

CommandOptions MakeListOptions(int page, int size) {
  CommandOptions options;
  options.options["page"] = std::to_string(page);
  options.options["size"] = std::to_string(size);
  options.options["filter"] = "all";
  return options;
}

PlannedResponse MakeMessageListResponse(const std::vector<MessageRow>& rows, int page_no,
                                        int page_size, int total_count, int total_page) {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"data\":[";
  for (size_t i = 0; i < rows.size(); ++i) {
    if (i > 0) {
      body << ",";
    }
    body << "{"
         << "\"messageCode\":\"" << JsonEscape(rows[i].message_code) << "\","
         << "\"message\":\"" << JsonEscape(rows[i].content) << "\","
         << "\"isRead\":" << (rows[i].read ? 1 : 0) << ","
         << "\"createTime\":\"" << JsonEscape(rows[i].created_at) << "\","
         << "\"extInfo\":\"" << JsonEscape(rows[i].extra_info) << "\""
         << "}";
  }
  body << "],\"page\":{\"pageNo\":" << page_no << ",\"pageSize\":" << page_size
       << ",\"count\":" << total_count << ",\"totalPage\":" << total_page << "}}";
  return {200, body.str(), "application/json"};
}

PlannedResponse MakeInstanceDetailResponse(const std::string& instance_code,
                                           const std::string& instance_name,
                                           const std::string& domain_code,
                                           const std::string& creator, int instance_status,
                                           const std::string& extra = "") {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":{"
       << "\"instanceCode\":\"" << JsonEscape(instance_code) << "\","
       << "\"instanceName\":\"" << JsonEscape(instance_name) << "\","
       << "\"domainCode\":\"" << JsonEscape(domain_code) << "\","
       << "\"domainName\":\"" << JsonEscape("domain-" + domain_code) << "\","
       << "\"authUserId\":\"" << JsonEscape(creator) << "\","
       << "\"authUserName\":\"" << JsonEscape(creator) << "\","
       << "\"userDisplayName\":\"" << JsonEscape(creator) << "\","
       << "\"instanceStatus\":" << instance_status << ","
       << "\"volumnSize\":2048,"
       << "\"createTime\":\"2026-04-03T10:00:00.000+08:00\"";
  if (!extra.empty()) {
    body << ",\"extra\":\"" << JsonEscape(extra) << "\"";
  }
  body << "}}";
  return {200, body.str(), "application/json"};
}

PlannedResponse MakeBackendErrorResponse(int result_code, const std::string& result_desc) {
  std::ostringstream body;
  body << "{\"resultCode\":" << result_code << ",\"resultDesc\":\"" << JsonEscape(result_desc)
       << "\",\"data\":null}";
  return {200, body.str(), "application/json"};
}

PlannedResponse MakeDomainDetailResponse(const std::string& domain_code, const std::string& creator,
                                         const std::string& public_key) {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":{"
       << "\"domainCode\":\"" << JsonEscape(domain_code) << "\","
       << "\"domainName\":\"" << JsonEscape("domain-" + domain_code) << "\","
       << "\"domainPubKey\":\"" << JsonEscape(public_key) << "\","
       << "\"remarks\":\"-\","
       << "\"authUserId\":\"" << JsonEscape(creator) << "\","
       << "\"authUserName\":\"" << JsonEscape(creator) << "\","
       << "\"userDisplayName\":\"" << JsonEscape(creator) << "\","
       << "\"createTime\":\"2026-04-03T10:00:00.000+08:00\","
       << "\"domainStatus\":1,"
       << "\"payType\":1,"
       << "\"visibleUsers\":[]"
       << "}}";
  return {200, body.str(), "application/json"};
}

PlannedResponse MakeInstanceApplyFilesResponse(const std::string& apply_code,
                                               const std::vector<ApplyFileRow>& rows) {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[";
  for (size_t i = 0; i < rows.size(); ++i) {
    if (i > 0) {
      body << ",";
    }
    body << "{"
         << "\"applyCode\":\"" << JsonEscape(apply_code) << "\","
         << "\"fileCode\":\"" << JsonEscape(rows[i].file_code) << "\","
         << "\"fileName\":\"" << JsonEscape(rows[i].file_name) << "\","
         << "\"filePath\":\"" << JsonEscape(rows[i].file_path) << "\","
         << "\"fileHash\":\"" << JsonEscape(rows[i].file_hash) << "\","
         << "\"fileSize\":" << rows[i].file_size << ","
         << "\"isMaster\":" << rows[i].is_master << ","
         << "\"isApproved\":" << rows[i].is_approved;
    if (!rows[i].approve_sign.empty()) {
      body << ",\"approveSign\":\"" << JsonEscape(rows[i].approve_sign) << "\"";
    }
    body << "}";
  }
  body << "]}";
  return {200, body.str(), "application/json"};
}

std::string MakeWhitelistMessageExtra(const std::string& domain_code,
                                      const std::string& instance_code,
                                      const std::string& apply_code, const std::string& file_code) {
  std::ostringstream ss;
  ss << "{\"event\":\"MSG_ADD_PROCESS_WHITELIST_PASS\","
     << "\"domainCode\":\"" << JsonEscape(domain_code) << "\","
     << "\"instanceCode\":\"" << JsonEscape(instance_code) << "\","
     << "\"applyCode\":\"" << JsonEscape(apply_code) << "\","
     << "\"fileCode\":\"" << JsonEscape(file_code) << "\","
     << "\"isApproved\":1}";
  return ss.str();
}

std::string MakeExportMessageExtra(const std::string& domain_code, const std::string& instance_code,
                                   const std::string& apply_code, const std::string& file_code) {
  std::ostringstream ss;
  ss << "{\"event\":\"MSG_EXPORT_FILE_PASS\","
     << "\"domainCode\":\"" << JsonEscape(domain_code) << "\","
     << "\"instanceCode\":\"" << JsonEscape(instance_code) << "\","
     << "\"applyCode\":\"" << JsonEscape(apply_code) << "\","
     << "\"fileCode\":\"" << JsonEscape(file_code) << "\","
     << "\"isApproved\":1}";
  return ss.str();
}

}  // namespace

int main() {
  CHECK_OR_FAIL(setenv("DV_TEST_SENTRY_DSN", "", 1) == 0,
                "failed to disable sentry by default for message auto-submit smoke");

  const std::string list_user_id = "user-message-auto-list";
  const std::string mixed_user_id = "user-message-auto-mixed";
  const std::string dep_only_success_user_id = "user-message-auto-dep-only-success";
  const std::string dep_failure_user_id = "user-message-auto-dep-failure";
  const std::string show_dep_user_id = "user-message-auto-show-dep";
  const std::string skip_mixed_user_id = "user-message-auto-skip-mixed";
  const std::string remote_nonrunning_user_id = "user-message-auto-remote-nonrunning";
  const std::string stale_missing_user_id = "user-message-auto-stale-missing";

  const encrypt_utils::KeyPair whitelist_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair export_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair mixed_success_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair mixed_failure_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair dep_only_success_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair dep_failure_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair dep_failure_wrong_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair show_dep_key_pair = encrypt_utils::GenerateKeyPair();
  const encrypt_utils::KeyPair skip_mixed_running_key_pair = encrypt_utils::GenerateKeyPair();

  const std::string whitelist_main_hash =
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  const std::string whitelist_dep_hash =
      "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  const std::string export_target_hash =
      "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
  const std::string export_other_hash =
      "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd";
  const std::string mixed_success_hash =
      "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
  const std::string mixed_failure_hash =
      "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff";
  const std::string dep_only_success_main_hash =
      "1212121212121212121212121212121212121212121212121212121212121212";
  const std::string dep_only_success_dep1_hash =
      "1313131313131313131313131313131313131313131313131313131313131313";
  const std::string dep_only_success_dep2_hash =
      "1414141414141414141414141414141414141414141414141414141414141414";
  const std::string dep_failure_main_hash =
      "1515151515151515151515151515151515151515151515151515151515151515";
  const std::string dep_failure_dep1_hash =
      "1616161616161616161616161616161616161616161616161616161616161616";
  const std::string dep_failure_dep2_hash =
      "1717171717171717171717171717171717171717171717171717171717171717";
  const std::string show_dep_main_hash =
      "1818181818181818181818181818181818181818181818181818181818181818";
  const std::string show_dep_dep_hash =
      "1919191919191919191919191919191919191919191919191919191919191919";
  const std::string skip_mixed_running_hash =
      "1111111111111111111111111111111111111111111111111111111111111111";

  const std::string whitelist_main_sign =
      BuildApproveSignOrDie(whitelist_key_pair.private_key, whitelist_main_hash);
  const std::string whitelist_dep_sign =
      BuildApproveSignOrDie(whitelist_key_pair.private_key, whitelist_dep_hash);
  const std::string export_target_sign =
      BuildApproveSignOrDie(export_key_pair.private_key, export_target_hash);
  const std::string export_other_sign =
      BuildApproveSignOrDie(export_key_pair.private_key, export_other_hash);
  const std::string mixed_success_sign =
      BuildApproveSignOrDie(mixed_success_key_pair.private_key, mixed_success_hash);
  const std::string mixed_failure_sign =
      BuildApproveSignOrDie(mixed_failure_key_pair.private_key, mixed_failure_hash);
  const std::string dep_only_success_main_sign =
      BuildApproveSignOrDie(dep_only_success_key_pair.private_key, dep_only_success_main_hash);
  const std::string dep_only_success_dep1_sign =
      BuildApproveSignOrDie(dep_only_success_key_pair.private_key, dep_only_success_dep1_hash);
  const std::string dep_only_success_dep2_sign =
      BuildApproveSignOrDie(dep_only_success_key_pair.private_key, dep_only_success_dep2_hash);
  const std::string dep_failure_main_sign =
      BuildApproveSignOrDie(dep_failure_key_pair.private_key, dep_failure_main_hash);
  const std::string dep_failure_dep1_sign =
      BuildApproveSignOrDie(dep_failure_key_pair.private_key, dep_failure_dep1_hash);
  const std::string dep_failure_dep2_sign =
      BuildApproveSignOrDie(dep_failure_wrong_key_pair.private_key, dep_failure_dep2_hash);
  const std::string show_dep_main_sign =
      BuildApproveSignOrDie(show_dep_key_pair.private_key, show_dep_main_hash);
  const std::string show_dep_dep_sign =
      BuildApproveSignOrDie(show_dep_key_pair.private_key, show_dep_dep_hash);
  const std::string skip_mixed_running_sign =
      BuildApproveSignOrDie(skip_mixed_running_key_pair.private_key, skip_mixed_running_hash);

  const std::vector<MessageRow> page2_rows = {
      {"page2-white-dep", "page2 whitelist dep pass", false, "2026-04-03T11:00:00.000+08:00",
       MakeWhitelistMessageExtra("D-page2-white", "I-page2-white", "A-page2-white",
                                 "F-page2-white-dep")},
      {"page2-white-main", "page2 whitelist main pass", false, "2026-04-03T11:00:01.000+08:00",
       MakeWhitelistMessageExtra("D-page2-white", "I-page2-white", "A-page2-white",
                                 "F-page2-white-main")},
      {"page2-export", "page2 export pass", false, "2026-04-03T11:00:02.000+08:00",
       MakeExportMessageExtra("D-page2-export", "I-page2-export", "A-page2-export",
                              "F-page2-export-target")}};

  const std::vector<MessageRow> mixed_rows = {
      {"mixed-success", "mixed success export", false, "2026-04-03T12:00:00.000+08:00",
       MakeExportMessageExtra("D-mixed-success", "I-mixed-success", "A-mixed-success",
                              "F-mixed-success")},
      {"mixed-failure", "mixed failure export", false, "2026-04-03T12:00:01.000+08:00",
       MakeExportMessageExtra("D-mixed-failure", "I-mixed-failure", "A-mixed-failure",
                              "F-mixed-failure")}};

  const std::vector<MessageRow> dep_only_success_rows = {
      {"dep-only-success-1", "dep only success 1", false, "2026-04-03T13:00:00.000+08:00",
       MakeWhitelistMessageExtra("D-dep-only-success", "I-dep-only-success", "A-dep-only-success",
                                 "F-dep-only-success-dep1")},
      {"dep-only-success-2", "dep only success 2", false, "2026-04-03T13:00:01.000+08:00",
       MakeWhitelistMessageExtra("D-dep-only-success", "I-dep-only-success", "A-dep-only-success",
                                 "F-dep-only-success-dep2")}};

  const std::vector<MessageRow> dep_failure_rows = {
      {"dep-failure-1", "dep failure 1", false, "2026-04-03T13:10:00.000+08:00",
       MakeWhitelistMessageExtra("D-dep-failure", "I-dep-failure", "A-dep-failure",
                                 "F-dep-failure-dep1")},
      {"dep-failure-2", "dep failure 2", false, "2026-04-03T13:10:01.000+08:00",
       MakeWhitelistMessageExtra("D-dep-failure", "I-dep-failure", "A-dep-failure",
                                 "F-dep-failure-dep2")}};

  const std::vector<MessageRow> skip_mixed_rows = {
      {"skip-mixed-running", "skip mixed running export", false, "2026-04-03T14:00:00.000+08:00",
       MakeExportMessageExtra("D-skip-mixed-running", "I-skip-mixed-running",
                              "A-skip-mixed-running", "F-skip-mixed-running")},
      {"skip-mixed-nonrunning", "skip mixed nonrunning export", false,
       "2026-04-03T14:00:01.000+08:00",
       MakeExportMessageExtra("D-skip-mixed-nonrunning", "I-skip-mixed-nonrunning",
                              "A-skip-mixed-nonrunning", "F-skip-mixed-nonrunning")}};

  const std::vector<MessageRow> remote_nonrunning_rows = {
      {"remote-nonrunning", "remote nonrunning export", false, "2026-04-03T15:00:00.000+08:00",
       MakeExportMessageExtra("D-remote-nonrunning", "I-remote-nonrunning", "A-remote-nonrunning",
                              "F-remote-nonrunning")}};

  const std::vector<MessageRow> stale_missing_rows = {
      {"stale-missing", "stale missing export", false, "2026-04-03T15:10:00.000+08:00",
       MakeExportMessageExtra("D-stale-missing", "I-stale-missing", "A-stale-missing",
                              "F-stale-missing")}};

  MiniHttpServer server(
      {MakeMessageListResponse(page2_rows, 2, 3, 15, 5),
       MakeInstanceDetailResponse("I-page2-white", "page2-white-instance", "D-page2-white",
                                  list_user_id, 3, "{\"trammel_domain_id\":\"3101\"}"),
       MakeDomainDetailResponse("D-page2-white", list_user_id, whitelist_key_pair.public_key),
       MakeInstanceApplyFilesResponse("A-page2-white",
                                      {{"F-page2-white-main", "page2-main", "/opt/page2-main",
                                        whitelist_main_hash, 100, 1, 1, whitelist_main_sign},
                                       {"F-page2-white-dep", "page2-dep", "/usr/lib/page2-dep.so",
                                        whitelist_dep_hash, 80, 0, 1, whitelist_dep_sign}}),
       MakeInstanceDetailResponse("I-page2-export", "page2-export-instance", "D-page2-export",
                                  list_user_id, 3),
       MakeDomainDetailResponse("D-page2-export", list_user_id, export_key_pair.public_key),
       MakeInstanceApplyFilesResponse(
           "A-page2-export",
           {{"F-page2-export-target", "page2-target.txt", "/exports/page2-target.txt",
             export_target_hash, 60, -1, 1, export_target_sign},
            {"F-page2-export-other", "page2-other.txt", "/exports/page2-other.txt",
             export_other_hash, 61, -1, 1, export_other_sign}}),
       MakeMessageListResponse(page2_rows, 2, 3, 15, 5),
       MakeInstanceApplyFilesResponse("A-page2-white",
                                      {{"F-page2-white-main", "page2-main", "/opt/page2-main",
                                        whitelist_main_hash, 100, 1, 1, whitelist_main_sign},
                                       {"F-page2-white-dep", "page2-dep", "/usr/lib/page2-dep.so",
                                        whitelist_dep_hash, 80, 0, 1, whitelist_dep_sign}}),
       MakeInstanceApplyFilesResponse(
           "A-page2-export",
           {{"F-page2-export-target", "page2-target.txt", "/exports/page2-target.txt",
             export_target_hash, 60, -1, 1, export_target_sign},
            {"F-page2-export-other", "page2-other.txt", "/exports/page2-other.txt",
             export_other_hash, 61, -1, 1, export_other_sign}}),
       MakeMessageListResponse(mixed_rows, 2, 2, 8, 4),
       MakeInstanceDetailResponse("I-mixed-success", "mixed-success-instance", "D-mixed-success",
                                  mixed_user_id, 3),
       MakeDomainDetailResponse("D-mixed-success", mixed_user_id,
                                mixed_success_key_pair.public_key),
       MakeInstanceApplyFilesResponse(
           "A-mixed-success",
           {{"F-mixed-success", "mixed-success.txt", "/exports/mixed-success.txt",
             mixed_success_hash, 40, -1, 1, mixed_success_sign}}),
       MakeInstanceDetailResponse("I-mixed-failure", "mixed-failure-instance", "D-mixed-failure",
                                  mixed_user_id, 3),
       MakeDomainDetailResponse("D-mixed-failure", mixed_user_id,
                                mixed_failure_key_pair.public_key),
       MakeInstanceApplyFilesResponse(
           "A-mixed-failure", {{"F-mixed-failure", "mixed-failure.txt", "", mixed_failure_hash, 41,
                                -1, 1, mixed_failure_sign}}),
       MakeMessageListResponse(dep_only_success_rows, 1, 2, 2, 1),
       MakeInstanceDetailResponse("I-dep-only-success", "dep-only-success-instance",
                                  "D-dep-only-success", dep_only_success_user_id, 3,
                                  "{\"trammel_domain_id\":\"4101\"}"),
       MakeDomainDetailResponse("D-dep-only-success", dep_only_success_user_id,
                                dep_only_success_key_pair.public_key),
       MakeInstanceApplyFilesResponse(
           "A-dep-only-success",
           {{"F-dep-only-success-main", "dep-only-success-main", "/opt/dep-only-success-main",
             dep_only_success_main_hash, 101, 1, 1, dep_only_success_main_sign},
            {"F-dep-only-success-dep1", "dep-only-success-dep1.so",
             "/usr/lib/dep-only-success-dep1.so", dep_only_success_dep1_hash, 81, 0, 1,
             dep_only_success_dep1_sign},
            {"F-dep-only-success-dep2", "dep-only-success-dep2.so",
             "/usr/lib/dep-only-success-dep2.so", dep_only_success_dep2_hash, 82, 0, 1,
             dep_only_success_dep2_sign}}),
       MakeMessageListResponse(dep_failure_rows, 1, 2, 2, 1),
       MakeInstanceDetailResponse("I-dep-failure", "dep-failure-instance", "D-dep-failure",
                                  dep_failure_user_id, 3, "{\"trammel_domain_id\":\"4102\"}"),
       MakeDomainDetailResponse("D-dep-failure", dep_failure_user_id,
                                dep_failure_key_pair.public_key),
       MakeInstanceApplyFilesResponse(
           "A-dep-failure",
           {{"F-dep-failure-main", "dep-failure-main", "/opt/dep-failure-main",
             dep_failure_main_hash, 102, 1, 1, dep_failure_main_sign},
            {"F-dep-failure-dep1", "dep-failure-dep1.so", "/usr/lib/dep-failure-dep1.so",
             dep_failure_dep1_hash, 83, 0, 1, dep_failure_dep1_sign},
            {"F-dep-failure-dep2", "dep-failure-dep2.so", "/usr/lib/dep-failure-dep2.so",
             dep_failure_dep2_hash, 84, 0, 1, dep_failure_dep2_sign}}),
       MakeInstanceDetailResponse("I-show-dep", "show-dep-instance", "D-show-dep", show_dep_user_id,
                                  3, "{\"trammel_domain_id\":\"4103\"}"),
       MakeDomainDetailResponse("D-show-dep", show_dep_user_id, show_dep_key_pair.public_key),
       MakeInstanceApplyFilesResponse(
           "A-show-dep", {{"F-show-dep-main", "show-dep-main", "/opt/show-dep-main",
                           show_dep_main_hash, 103, 1, 1, show_dep_main_sign},
                          {"F-show-dep-dep", "show-dep-lib.so", "/usr/lib/show-dep-lib.so",
                           show_dep_dep_hash, 85, 0, 1, show_dep_dep_sign}}),
       MakeMessageListResponse(skip_mixed_rows, 1, 2, 2, 1),
       MakeDomainDetailResponse("D-skip-mixed-running", skip_mixed_user_id,
                                skip_mixed_running_key_pair.public_key),
       MakeInstanceApplyFilesResponse(
           "A-skip-mixed-running",
           {{"F-skip-mixed-running", "skip-mixed-running.txt", "/exports/skip-mixed-running.txt",
             skip_mixed_running_hash, 51, -1, 1, skip_mixed_running_sign}}),
       MakeMessageListResponse(remote_nonrunning_rows, 1, 1, 1, 1),
       MakeInstanceDetailResponse("I-remote-nonrunning", "remote-nonrunning-instance",
                                  "D-remote-nonrunning", remote_nonrunning_user_id, 5),
       MakeMessageListResponse(stale_missing_rows, 1, 1, 1, 1),
       MakeBackendErrorResponse(400, "实例不存在")});
  CHECK_OR_FAIL(server.ok(), "failed to start shared auto-submit server");
  CHECK_OR_FAIL(setenv("DV_TEST_DOMAIN_MGR_SERVICE_URL", server.BaseUrl().c_str(), 1) == 0,
                "failed to set shared auto-submit server env");

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare list success fixture");

    const User user = MakeUser(list_user_id, "token-message-auto-list");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed list success user");

    std::vector<std::string> proc_calls;
    std::vector<std::string> file_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_proc_whitelist = [&](int domain_id, const std::string& path,
                                   const std::string& hash_hex, std::string& error) {
      error.clear();
      proc_calls.push_back("proc:" + std::to_string(domain_id) + ":" + path + ":" + hash_hex);
      return true;
    };
    hooks.add_file_whitelist = [&](const std::string& path, const std::string& hash_hex,
                                   std::string& error) {
      error.clear();
      file_calls.push_back("file:" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    int rc = 0;
    const std::string first_output = CaptureListOutput(MakeListOptions(2, 3), &rc);
    CHECK_OR_FAIL(rc == 0, "page2 list should succeed");
    CHECK_OR_FAIL(server.requests().size() == 7,
                  "page2 list should only fetch current page and current-page auto-submit data");
    CHECK_OR_FAIL(proc_calls.size() == 1,
                  "page2 whitelist message should submit only the master program");
    CHECK_OR_FAIL(file_calls.size() == 1,
                  "page2 export message should submit only the current message file");
    CHECK_OR_FAIL(proc_calls[0] == "proc:3101:/opt/page2-main:" + whitelist_main_hash,
                  "whitelist auto-submit should use main program path and hash");
    CHECK_OR_FAIL(file_calls[0] == "file:/exports/page2-target.txt:" + export_target_hash,
                  "export auto-submit should use the target file path and hash");
    CHECK_OR_FAIL(first_output.find("页码: 2/5") != std::string::npos,
                  "page2 list should still render backend page footer");
    CHECK_OR_FAIL(first_output.find("【验证成功的授权列表】") != std::string::npos &&
                      first_output.find("A-page2-white") != std::string::npos &&
                      first_output.find("A-page2-export") != std::string::npos,
                  "page2 list should print auto-submit success summary");
    CHECK_OR_FAIL(first_output.find("暂无验证失败的授权项。") != std::string::npos,
                  "page2 list should print empty failure summary when all submits succeed");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after first page2 list");
    auto whitelist_audit = db.GetAuditByApplyCode("A-page2-white");
    CHECK_OR_FAIL(whitelist_audit != nullptr && whitelist_audit->file_items.size() == 2,
                  "whitelist audit should be backfilled into local cache");
    CHECK_OR_FAIL(whitelist_audit->file_items[0].kernel_submitted &&
                      !whitelist_audit->file_items[1].kernel_submitted,
                  "only the whitelist master item should be marked as submitted");
    auto export_audit = db.GetAuditByApplyCode("A-page2-export");
    CHECK_OR_FAIL(export_audit != nullptr && export_audit->file_items.size() == 2,
                  "export audit should be backfilled into local cache");
    CHECK_OR_FAIL(export_audit->file_items[0].kernel_submitted &&
                      !export_audit->file_items[1].kernel_submitted,
                  "only the message target export file should be marked as submitted");

    CHECK_OR_FAIL(first_output.find("消息关联的应用白名单文件不是主程序") == std::string::npos,
                  "page2 list should no longer fail dependency whitelist messages");

    const std::string second_output = CaptureListOutput(MakeListOptions(2, 3), &rc);
    CHECK_OR_FAIL(rc == 0, "page2 list repeat should succeed");
    CHECK_OR_FAIL(server.requests().size() == 10,
                  "page2 list repeat should reuse local caches and refresh only page files state");
    CHECK_OR_FAIL(proc_calls.size() == 1 && file_calls.size() == 1,
                  "revisiting the same page should not resubmit kernel-submitted items");
    CHECK_OR_FAIL(second_output.find("【验证成功的授权列表】") == std::string::npos &&
                      second_output.find("【验证失败的授权列表】") == std::string::npos,
                  "revisiting the same page should not print summary when no attempts happen");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare mixed-result fixture");

    const User user = MakeUser(mixed_user_id, "token-message-auto-mixed");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed mixed-result user");

    const size_t request_count_before = server.requests().size();

    std::vector<std::string> file_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string& path, const std::string& hash_hex,
                                   std::string& error) {
      error.clear();
      file_calls.push_back("file:" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    int rc = 0;
    const std::string output = CaptureListOutput(MakeListOptions(2, 2), &rc);
    CHECK_OR_FAIL(rc == 0, "mixed-result list should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 7,
                  "mixed-result list should fetch only current-page auto-submit data");
    CHECK_OR_FAIL(file_calls.size() == 1 &&
                      file_calls[0] == "file:/exports/mixed-success.txt:" + mixed_success_hash,
                  "mixed-result list should only submit the successful export item");
    CHECK_OR_FAIL(output.find("【验证成功的授权列表】") != std::string::npos &&
                      output.find("A-mixed-success") != std::string::npos,
                  "mixed-result list should print success summary");
    CHECK_OR_FAIL(output.find("【验证失败的授权列表】") != std::string::npos &&
                      output.find("A-mixed-failure") != std::string::npos &&
                      output.find("缺少 file_path") != std::string::npos,
                  "mixed-result list should print failure summary with the reason");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after mixed-result list");
    auto success_audit = db.GetAuditByApplyCode("A-mixed-success");
    auto failure_audit = db.GetAuditByApplyCode("A-mixed-failure");
    CHECK_OR_FAIL(success_audit != nullptr && !success_audit->file_items.empty() &&
                      success_audit->file_items.front().kernel_submitted,
                  "mixed-result success audit should persist kernel_submitted");
    CHECK_OR_FAIL(failure_audit != nullptr && !failure_audit->file_items.empty() &&
                      !failure_audit->file_items.front().kernel_submitted,
                  "mixed-result failure audit should remain retryable");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare dep-only-success fixture");

    const User user = MakeUser(dep_only_success_user_id, "token-message-auto-dep-only-success");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed dep-only-success user");

    std::vector<std::string> proc_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_proc_whitelist = [&](int domain_id, const std::string& path,
                                   const std::string& hash_hex, std::string& error) {
      error.clear();
      proc_calls.push_back("proc:" + std::to_string(domain_id) + ":" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureListOutput(MakeListOptions(1, 2), &rc);
    CHECK_OR_FAIL(rc == 0, "dep-only-success list should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 4,
                  "dep-only-success list should aggregate dependency messages by applyCode");
    CHECK_OR_FAIL(
        proc_calls.size() == 1 &&
            proc_calls[0] == "proc:4101:/opt/dep-only-success-main:" + dep_only_success_main_hash,
        "dep-only-success list should submit the whitelist main program");
    CHECK_OR_FAIL(output.find("A-dep-only-success") != std::string::npos,
                  "dep-only-success list should summarize the whitelist apply");
    CHECK_OR_FAIL(output.find("暂无验证失败的授权项。") != std::string::npos,
                  "dep-only-success list should keep the failure summary empty");
    CHECK_OR_FAIL(output.find("消息关联的应用白名单文件不是主程序") == std::string::npos,
                  "dep-only-success list should not report dependency/main mismatch");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after dep-only-success list");
    auto audit = db.GetAuditByApplyCode("A-dep-only-success");
    CHECK_OR_FAIL(audit != nullptr && audit->file_items.size() == 3,
                  "dep-only-success whitelist audit should be cached");
    CHECK_OR_FAIL(audit->file_items[0].kernel_submitted && !audit->file_items[1].kernel_submitted &&
                      !audit->file_items[2].kernel_submitted,
                  "dep-only-success should mark only the main program as submitted");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare dep-failure fixture");

    const User user = MakeUser(dep_failure_user_id, "token-message-auto-dep-failure");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed dep-failure user");

    std::vector<std::string> proc_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_proc_whitelist = [&](int domain_id, const std::string& path,
                                   const std::string& hash_hex, std::string& error) {
      error.clear();
      proc_calls.push_back("proc:" + std::to_string(domain_id) + ":" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureListOutput(MakeListOptions(1, 2), &rc);
    CHECK_OR_FAIL(rc == 0, "dep-failure list should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 4,
                  "dep-failure list should aggregate dependency messages by applyCode");
    CHECK_OR_FAIL(proc_calls.empty(),
                  "dep-failure list should not submit when any dependency verify fails");
    CHECK_OR_FAIL(output.find("A-dep-failure") != std::string::npos,
                  "dep-failure list should summarize the whitelist apply");
    CHECK_OR_FAIL(output.find("/usr/lib/dep-failure-dep2.so") != std::string::npos,
                  "dep-failure list should include the failing dependency path in the reason");
    CHECK_OR_FAIL(output.find("消息关联的应用白名单文件不是主程序") == std::string::npos,
                  "dep-failure list should not report dependency/main mismatch");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after dep-failure list");
    auto audit = db.GetAuditByApplyCode("A-dep-failure");
    CHECK_OR_FAIL(audit != nullptr && audit->file_items.size() == 3,
                  "dep-failure whitelist audit should be cached");
    CHECK_OR_FAIL(!audit->file_items[0].kernel_submitted &&
                      !audit->file_items[1].kernel_submitted &&
                      !audit->file_items[2].kernel_submitted,
                  "dep-failure should keep all whitelist items retryable");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare show-dep fixture");

    const User user = MakeUser(show_dep_user_id, "token-message-auto-show-dep");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed show-dep user");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "failed to open show-dep database");
    CHECK_OR_FAIL(
        db.AddMessage(MakeMessage(
            user.auth_user_id, "show-dep-msg", "show whitelist dep success", true,
            "2026-04-03T13:20:00.000+08:00",
            MakeWhitelistMessageExtra("D-show-dep", "I-show-dep", "A-show-dep", "F-show-dep-dep"))),
        "failed to seed show-dep message");

    std::vector<std::string> proc_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_proc_whitelist = [&](int domain_id, const std::string& path,
                                   const std::string& hash_hex, std::string& error) {
      error.clear();
      proc_calls.push_back("proc:" + std::to_string(domain_id) + ":" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("show-dep-msg");
    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "show-dep should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 3,
                  "show-dep should refresh instance/domain/files once");
    CHECK_OR_FAIL(proc_calls.size() == 1 &&
                      proc_calls[0] == "proc:4103:/opt/show-dep-main:" + show_dep_main_hash,
                  "show-dep should submit the whitelist main program");
    CHECK_OR_FAIL(output.find("A-show-dep") != std::string::npos &&
                      output.find("【验证成功的授权列表】") != std::string::npos,
                  "show-dep should print the whitelist success summary");
    CHECK_OR_FAIL(output.find("消息关联的应用白名单文件不是主程序") == std::string::npos,
                  "show-dep should not report dependency/main mismatch");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare skip-mixed fixture");

    const User user = MakeUser(skip_mixed_user_id, "token-message-auto-skip-mixed");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed skip-mixed user");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "failed to open skip-mixed database");
    DomainInstance running_instance = MakeInstance("I-skip-mixed-running", "D-skip-mixed-running",
                                                   user.auth_user_id, "skip-mixed-running");
    DomainInstance nonrunning_instance =
        MakeInstance("I-skip-mixed-nonrunning", "D-skip-mixed-nonrunning", user.auth_user_id,
                     "skip-mixed-nonrunning", "", "已关闭");
    CHECK_OR_FAIL(db.SaveDomainInstance(running_instance),
                  "failed to seed skip-mixed running instance");
    CHECK_OR_FAIL(db.SaveDomainInstance(nonrunning_instance),
                  "failed to seed skip-mixed nonrunning instance");

    const size_t request_count_before = server.requests().size();
    std::vector<std::string> file_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string& path, const std::string& hash_hex,
                                   std::string& error) {
      error.clear();
      file_calls.push_back("file:" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    int rc = 0;
    const std::string output = CaptureListOutput(MakeListOptions(1, 2), &rc);
    CHECK_OR_FAIL(rc == 0, "skip-mixed list should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 3,
                  "skip-mixed list should only fetch running-item submit prerequisites");
    CHECK_OR_FAIL(
        file_calls.size() == 1 &&
            file_calls[0] == "file:/exports/skip-mixed-running.txt:" + skip_mixed_running_hash,
        "skip-mixed list should submit only the running item");
    CHECK_OR_FAIL(output.find("A-skip-mixed-running") != std::string::npos,
                  "skip-mixed list should summarize the running item");
    CHECK_OR_FAIL(output.find("暂无验证失败的授权项。") != std::string::npos,
                  "skip-mixed list should keep the failure summary empty");

    CHECK_OR_FAIL(db.Open(), "database should reopen after skip-mixed list");
    auto running_audit = db.GetAuditByApplyCode("A-skip-mixed-running");
    auto skipped_audit = db.GetAuditByApplyCode("A-skip-mixed-nonrunning");
    CHECK_OR_FAIL(running_audit != nullptr && !running_audit->file_items.empty() &&
                      running_audit->file_items.front().kernel_submitted,
                  "skip-mixed running audit should persist kernel_submitted");
    CHECK_OR_FAIL(skipped_audit == nullptr,
                  "skip-mixed nonrunning item should not create local audit state");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare remote-nonrunning fixture");

    const User user = MakeUser(remote_nonrunning_user_id, "token-message-auto-remote-nonrunning");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed remote-nonrunning user");

    const size_t request_count_before = server.requests().size();
    std::vector<std::string> file_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string& path, const std::string& hash_hex,
                                   std::string& error) {
      error.clear();
      file_calls.push_back("file:" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    int rc = 0;
    const std::string output = CaptureListOutput(MakeListOptions(1, 1), &rc);
    CHECK_OR_FAIL(rc == 0, "remote-nonrunning list should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 2,
                  "remote-nonrunning list should stop after instance detail");
    CHECK_OR_FAIL(file_calls.empty(),
                  "remote-nonrunning list should not submit nonrunning instances");
    CHECK_OR_FAIL(output.find("【验证成功的授权列表】") == std::string::npos &&
                      output.find("【验证失败的授权列表】") == std::string::npos,
                  "remote-nonrunning list should not print auto-submit summary");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after remote-nonrunning list");
    auto instance = db.GetDomainInstance("I-remote-nonrunning");
    CHECK_OR_FAIL(instance != nullptr && instance->status == "已关闭",
                  "remote-nonrunning list should cache the refreshed nonrunning status");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare stale-missing fixture");

    const User user = MakeUser(stale_missing_user_id, "token-message-auto-stale-missing");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed stale-missing user");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "failed to open stale-missing database");
    DomainInstance stale_instance = MakeInstance("I-stale-missing", "D-stale-missing",
                                                 user.auth_user_id, "stale-missing", "", "未知");
    CHECK_OR_FAIL(db.SaveDomainInstance(stale_instance),
                  "failed to seed stale-missing local instance");

    const size_t request_count_before = server.requests().size();
    std::vector<std::string> file_calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string& path, const std::string& hash_hex,
                                   std::string& error) {
      error.clear();
      file_calls.push_back("file:" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    int rc = 0;
    const std::string output = CaptureListOutput(MakeListOptions(1, 1), &rc);
    CHECK_OR_FAIL(rc == 0, "stale-missing list should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 2,
                  "stale-missing list should stop after instance-missing detail");
    CHECK_OR_FAIL(file_calls.empty(), "stale-missing list should not submit missing instances");
    CHECK_OR_FAIL(output.find("【验证成功的授权列表】") == std::string::npos &&
                      output.find("【验证失败的授权列表】") == std::string::npos,
                  "stale-missing list should not print auto-submit summary");
    CHECK_OR_FAIL(db.Open(), "database should reopen after stale-missing list");
    CHECK_OR_FAIL(!db.GetDomainInstance("I-stale-missing"),
                  "stale-missing list should delete stale local instance cache");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "failed to prepare show skip fixture");

    const User user = MakeUser("user-message-auto-show", "");
    CHECK_OR_FAIL(SeedUserSession(user), "failed to seed show skip user");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "failed to open show skip database");
    DomainInstance nonrunning_instance =
        MakeInstance("I-show-skip", "D-show-skip", user.auth_user_id, "show-skip", "", "已关闭");
    CHECK_OR_FAIL(db.SaveDomainInstance(nonrunning_instance),
                  "failed to seed show skip local instance");
    CHECK_OR_FAIL(
        db.AddMessage(MakeMessage(
            user.auth_user_id, "show-auto-skip", "show auto submit skip", true,
            "2026-04-03T13:00:00.000+08:00",
            MakeExportMessageExtra("D-show-skip", "I-show-skip", "A-show-skip", "F-show-skip"))),
        "failed to seed show skip message");

    CommandOptions options;
    options.positional_args.push_back("show-auto-skip");
    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "message show should still succeed when auto-submit is skipped");
    CHECK_OR_FAIL(output.find("消息详情") != std::string::npos,
                  "message show should still render the detail header for skipped items");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "message show skip should not add backend requests");
    CHECK_OR_FAIL(output.find("【验证成功的授权列表】") == std::string::npos &&
                      output.find("【验证失败的授权列表】") == std::string::npos,
                  "message show skip should not print auto-submit summary");
  }

  return 0;
}
