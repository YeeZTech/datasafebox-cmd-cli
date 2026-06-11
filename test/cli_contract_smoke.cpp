#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/sentry_client.h"
#include "utils/table_printer.h"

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

PlannedResponse MakeInstanceDetailResponse(const std::string& instance_code,
                                           const std::string& instance_name, int instance_status,
                                           const std::string& auth_user_id,
                                           const std::string& extra = "",
                                           const std::string& encrypted_domain_pri_key = "") {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":{"
       << "\"instanceCode\":\"" << JsonEscape(instance_code) << "\","
       << "\"instanceName\":\"" << JsonEscape(instance_name) << "\","
       << "\"domainCode\":\"domain-smoke\","
       << "\"domainName\":\"SmokeDomain\","
       << "\"authUserId\":\"" << JsonEscape(auth_user_id) << "\","
       << "\"authUserName\":\"tester\","
       << "\"userDisplayName\":\"Tester\","
       << "\"instanceStatus\":" << instance_status << ","
       << "\"volumnSize\":2048,"
       << "\"createTime\":\"2026-04-01T12:10:00.000+08:00\"";
  if (!encrypted_domain_pri_key.empty()) {
    body << ",\"encryptedDomainPriKey\":\"" << JsonEscape(encrypted_domain_pri_key) << "\"";
  }
  if (!extra.empty()) {
    body << ",\"extra\":\"" << JsonEscape(extra) << "\"";
  }
  body << "}}";
  return {200, body.str(), "application/json"};
}

PlannedResponse MakeDomainDetailResponse(const std::string& domain_code,
                                         const std::string& auth_user_id) {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":{"
       << "\"domainCode\":\"" << JsonEscape(domain_code) << "\","
       << "\"domainName\":\"SmokeDomain\","
       << "\"domainPubKey\":\"pub-smoke\","
       << "\"authUserId\":\"" << JsonEscape(auth_user_id) << "\","
       << "\"authUserName\":\"owner\","
       << "\"userDisplayName\":\"Owner\","
       << "\"domainStatus\":1"
       << "}}";
  return {200, body.str(), "application/json"};
}

PlannedResponse MakeBackendErrorResponse(int status_code, int result_code,
                                         const std::string& result_desc) {
  std::ostringstream body;
  body << "{\"resultCode\":" << result_code << ",\"resultDesc\":\"" << JsonEscape(result_desc)
       << "\"}";
  return {status_code, body.str(), "application/json"};
}

PlannedResponse MakeInstanceApplyCreateResponse(
    const std::string& apply_code,
    const std::vector<std::pair<std::string, std::string>>& file_codes_and_names) {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":{"
       << "\"applyCode\":\"" << JsonEscape(apply_code) << "\","
       << "\"fileList\":[";
  for (size_t i = 0; i < file_codes_and_names.size(); ++i) {
    if (i > 0) {
      body << ",";
    }
    body << "{"
         << "\"fileCode\":\"" << JsonEscape(file_codes_and_names[i].first) << "\","
         << "\"fileName\":\"" << JsonEscape(file_codes_and_names[i].second) << "\""
         << "}";
  }
  body << "]}}";
  return {200, body.str(), "application/json"};
}

struct ApplyListFileRow {
  std::string file_code;
  std::string file_name;
  long long file_size = 0;
  int is_approved = 0;
};

struct ApplyFilesFileRow {
  std::string file_code;
  std::string file_name;
  std::string file_hash;
  long long file_size = 0;
  int is_approved = 0;
  std::string approve_sign;
  std::string approve_time;
  std::string reject_reason;
};

PlannedResponse MakeInstanceApplyListResponse(const std::string& apply_code,
                                              const std::string& instance_code,
                                              const std::string& instance_name,
                                              const std::string& applicant,
                                              const std::vector<ApplyListFileRow>& files,
                                              const std::string& apply_time) {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[";
  for (size_t i = 0; i < files.size(); ++i) {
    if (i > 0) {
      body << ",";
    }
    body << "{"
         << "\"applyCode\":\"" << JsonEscape(apply_code) << "\","
         << "\"instanceCode\":\"" << JsonEscape(instance_code) << "\","
         << "\"instanceName\":\"" << JsonEscape(instance_name) << "\","
         << "\"authUserId\":\"" << JsonEscape(applicant) << "\","
         << "\"authUserName\":\"tester\","
         << "\"userDisplayName\":\"Tester\","
         << "\"fileCode\":\"" << JsonEscape(files[i].file_code) << "\","
         << "\"fileName\":\"" << JsonEscape(files[i].file_name) << "\","
         << "\"fileSize\":" << files[i].file_size << ","
         << "\"isApproved\":" << files[i].is_approved << ","
         << "\"applyTime\":\"" << JsonEscape(apply_time) << "\""
         << "}";
  }
  body << "]}";
  return {200, body.str(), "application/json"};
}

PlannedResponse MakeInstanceApplyFilesResponse(const std::string& apply_code,
                                               const std::vector<ApplyFilesFileRow>& files) {
  std::ostringstream body;
  body << "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":[";
  for (size_t i = 0; i < files.size(); ++i) {
    if (i > 0) {
      body << ",";
    }
    body << "{"
         << "\"applyCode\":\"" << JsonEscape(apply_code) << "\","
         << "\"fileCode\":\"" << JsonEscape(files[i].file_code) << "\","
         << "\"fileName\":\"" << JsonEscape(files[i].file_name) << "\","
         << "\"fileHash\":\"" << JsonEscape(files[i].file_hash) << "\","
         << "\"fileSize\":" << files[i].file_size << ","
         << "\"isApproved\":" << files[i].is_approved << ",";
    if (!files[i].approve_sign.empty()) {
      body << "\"approveSign\":\"" << JsonEscape(files[i].approve_sign) << "\",";
    }
    if (!files[i].approve_time.empty()) {
      body << "\"approveTime\":\"" << JsonEscape(files[i].approve_time) << "\",";
    }
    if (!files[i].reject_reason.empty()) {
      body << "\"rejectReason\":\"" << JsonEscape(files[i].reject_reason) << "\",";
    }
    body << "\"_end\":0}";
  }
  body << "]}";
  std::string payload = body.str();
  std::string needle = ",\"_end\":0}";
  size_t pos = 0;
  while ((pos = payload.find(needle, pos)) != std::string::npos) {
    payload.erase(pos, needle.size());
    payload.insert(pos, "}");
  }
  return {200, payload, "application/json"};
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
  ScopedOutputCapture()
      : old_cout(std::cout.rdbuf(stream.rdbuf())), old_cerr(std::cerr.rdbuf(stream.rdbuf())) {}
  ~ScopedOutputCapture() {
    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);
  }

  std::string str() const { return stream.str(); }

  std::ostringstream stream;
  std::streambuf* old_cout;
  std::streambuf* old_cerr;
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

struct ScopedStartHooks {
  explicit ScopedStartHooks(const instance_commands::internal::StartHooks& hooks) {
    instance_commands::internal::SetStartHooksForTest(hooks);
  }

  ~ScopedStartHooks() { instance_commands::internal::ResetStartHooksForTest(); }
};

struct ScopedCreateDiskHooks {
  explicit ScopedCreateDiskHooks(const instance_commands::internal::CreateDiskHooks& hooks) {
    instance_commands::internal::SetCreateDiskHooksForTest(hooks);
  }

  ~ScopedCreateDiskHooks() { instance_commands::internal::ResetCreateDiskHooksForTest(); }
};

struct ScopedSubmitHooks {
  explicit ScopedSubmitHooks(const instance_commands::internal::SubmitHooks& hooks) {
    instance_commands::internal::SetSubmitHooksForTest(hooks);
  }

  ~ScopedSubmitHooks() { instance_commands::internal::ResetSubmitHooksForTest(); }
};

struct ScopedEnvVar {
  explicit ScopedEnvVar(const std::string& key, const std::string& value) : key(key) {
    const char* current = std::getenv(key.c_str());
    if (current) {
      had_old_value = true;
      old_value = current;
    }
    setenv(key.c_str(), value.c_str(), 1);
  }

  ~ScopedEnvVar() {
    if (had_old_value) {
      setenv(key.c_str(), old_value.c_str(), 1);
    } else {
      unsetenv(key.c_str());
    }
  }

  std::string key;
  std::string old_value;
  bool had_old_value = false;
};

User MakeUser(const std::string& auth_user_id, const std::string& token) {
  User user;
  user.username = "tester";
  user.auth_user_id = auth_user_id;
  user.auth_user_name = "Tester";
  user.token = token;
  return user;
}

Domain MakeCreateDomain(const std::string& auth_user_id) {
  Domain domain;
  domain.domain_code = "domain-create";
  domain.name = "CreateDomain";
  domain.creator = auth_user_id;
  domain.status = "运行中";
  domain.payer = "创建者";
  domain.description = "create fixture";
  domain.public_key = "pub-create";
  domain.private_key = "pri-create";
  domain.created_at = "2026-03-31T00:00:00.000+00:00";
  domain.updated_at = "2026-03-31T00:00:00.000+00:00";
  domain.visible_users = {{"domain-create", auth_user_id}};
  return domain;
}

Domain MakeStartDomain(const std::string& creator, const std::string& private_key = "") {
  Domain domain;
  domain.domain_code = "domain-smoke";
  domain.name = "SmokeDomain";
  domain.creator = creator;
  domain.status = "运行中";
  domain.payer = "创建者";
  domain.description = "start fixture";
  domain.public_key = "pub-smoke";
  domain.private_key = private_key;
  domain.created_at = "2026-03-31T00:00:00.000+00:00";
  domain.updated_at = "2026-03-31T00:00:00.000+00:00";
  if (!creator.empty()) {
    domain.visible_users = {{"domain-smoke", creator}};
  }
  return domain;
}

DomainInstance MakeDeleteInstance(const std::string& instance_code, const std::string& creator,
                                  const std::string& disk_partition,
                                  const std::string& instance_name,
                                  const std::string& status = "已授权",
                                  const std::string& extra = "") {
  DomainInstance instance;
  instance.instance_code = instance_code;
  instance.domain_code = "domain-smoke";
  instance.status = status;
  instance.name = instance_name;
  instance.creator = creator;
  instance.disk_partition = disk_partition;
  instance.created_at = "2026-03-31T00:00:00.000+00:00";
  instance.extra = extra;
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

bool SeedCreateFixture(const std::string& auth_user_id, const std::string& token) {
  Database& db = Database::GetInstance();
  db.Close();
  if (!db.SaveSession(auth_user_id) || !db.Open()) {
    return false;
  }

  return db.UpsertUserByAuthUserId(MakeUser(auth_user_id, token)) &&
         db.UpsertDomainCache(MakeCreateDomain(auth_user_id));
}

bool SeedStartFixture(const std::string& auth_user_id, const std::string& token,
                      const Domain& domain, const DomainInstance& instance) {
  Database& db = Database::GetInstance();
  db.Close();
  if (!db.SaveSession(auth_user_id) || !db.Open()) {
    return false;
  }

  Domain domain_copy = domain;
  DomainInstance instance_copy = instance;
  return db.UpsertUserByAuthUserId(MakeUser(auth_user_id, token)) &&
         db.UpsertDomainCache(domain_copy) && db.SaveDomainInstance(instance_copy);
}

bool SeedExportFixture(const std::string& auth_user_id, const std::string& token,
                       const DomainInstance& instance) {
  Database& db = Database::GetInstance();
  db.Close();
  if (!db.SaveSession(auth_user_id) || !db.Open()) {
    return false;
  }

  DomainInstance instance_copy = instance;
  return db.UpsertUserByAuthUserId(MakeUser(auth_user_id, token)) &&
         db.SaveDomainInstance(instance_copy);
}

Audit MakeAudit(const std::string& apply_code, int apply_type, const std::string& instance_code,
                const std::string& domain_code, const std::string& applicant,
                const std::string& status, const std::vector<FileItem>& file_items,
                const std::string& apply_time) {
  Audit audit;
  audit.apply_code = apply_code;
  audit.apply_type = apply_type;
  audit.instance_code = instance_code;
  audit.domain_code = domain_code;
  audit.applicant = applicant;
  audit.file_count = static_cast<int>(file_items.size());
  audit.total_file_size = 0;
  for (const auto& item : file_items) {
    audit.total_file_size += item.file_size;
  }
  audit.status = status;
  audit.apply_time = apply_time;
  audit.file_items = file_items;
  return audit;
}

bool SeedShowFixture(const std::string& auth_user_id, const std::string& token,
                     const Domain& domain, const DomainInstance& instance,
                     const std::vector<Audit>& audits) {
  Database& db = Database::GetInstance();
  db.Close();
  if (!db.SaveSession(auth_user_id) || !db.Open()) {
    return false;
  }

  Domain domain_copy = domain;
  DomainInstance instance_copy = instance;
  if (!db.UpsertUserByAuthUserId(MakeUser(auth_user_id, token)) ||
      !db.UpsertDomainCache(domain_copy) || !db.SaveDomainInstance(instance_copy)) {
    return false;
  }
  for (auto audit : audits) {
    if (!db.CreateAudit(audit)) {
      return false;
    }
  }
  return true;
}

std::string CaptureCreateOutput(const CommandOptions& options, int* rc) {
  ScopedOutputCapture scoped_output;
  const int result = instance_commands::Create(options);
  if (rc) {
    *rc = result;
  }
  return scoped_output.str();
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

std::string CaptureStartOutput(const CommandOptions& options, const std::string& input, int* rc) {
  ScopedInputCapture scoped_input(input);
  ScopedOutputCapture scoped_output;
  const int result = instance_commands::Start(options);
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

std::string CaptureShowOutput(const CommandOptions& options, int* rc) {
  ScopedOutputCapture scoped_output;
  const int result = instance_commands::Show(options);
  if (rc) {
    *rc = result;
  }
  return scoped_output.str();
}

std::string CaptureExportOutput(const CommandOptions& options, int* rc) {
  ScopedOutputCapture scoped_output;
  const int result = instance_commands::ExportFile(options);
  if (rc) {
    *rc = result;
  }
  return scoped_output.str();
}

std::string CaptureParserOutput(const std::vector<std::string>& args, int* rc) {
  ScopedOutputCapture scoped_output;
  CommandParser parser = MakeParser(args);
  const int result = parser.Execute();
  if (rc) {
    *rc = result;
  }
  return scoped_output.str();
}

bool BuildEncryptedDomainPriKey(const std::string& domain_creator, const std::string& domain_code,
                                const std::string& plaintext, std::string& encrypted_domain_pri_key,
                                std::string& error) {
  error.clear();
  return encrypt_utils::EncryptTextForAuthUserId(plaintext, domain_creator + domain_code,
                                                 encrypted_domain_pri_key, error);
}

bool WriteTextFile(const std::filesystem::path& path, const std::string& contents) {
  std::error_code error;
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
      return false;
    }
  }

  std::ofstream stream(path, std::ios::binary);
  if (!stream) {
    return false;
  }
  stream << contents;
  return static_cast<bool>(stream);
}

bool HasSentryEnvelope(const std::vector<CapturedRequest>& requests, const std::string& message) {
  for (const auto& request : requests) {
    if (request.method != "POST" || request.target.find("/api/20/envelope/") != 0) {
      continue;
    }
    if (request.body.find(message) == std::string::npos) {
      continue;
    }
    return true;
  }
  return false;
}

}  // namespace

int main() {
  CHECK_OR_FAIL(setenv("DV_TEST_SENTRY_DSN", "", 1) == 0,
                "failed to disable sentry by default for cli smoke");

  std::string start_success_key;
  std::string start_creator_missing_key;
  std::string encrypt_error;
  CHECK_OR_FAIL(
      BuildEncryptedDomainPriKey("domain-owner-start-success", "domain-smoke",
                                 "runtime-start-success", start_success_key, encrypt_error),
      "failed to build start success encrypted key: " + encrypt_error);
  CHECK_OR_FAIL(BuildEncryptedDomainPriKey("domain-owner-start-creator-empty", "domain-smoke",
                                           "runtime-start-creator-empty", start_creator_missing_key,
                                           encrypt_error),
                "failed to build creator-empty encrypted key: " + encrypt_error);

  const encrypt_utils::KeyPair show_key_pair = encrypt_utils::GenerateKeyPair();
  CHECK_OR_FAIL(!show_key_pair.private_key.empty() && !show_key_pair.public_key.empty(),
                "failed to generate show auto-submit key pair");

  auto hex_repeat = [](char ch) { return std::string(64, ch); };
  const std::string whitelist_hash = hex_repeat('a');
  const std::string export_hash_1 = hex_repeat('b');
  const std::string export_hash_2 = hex_repeat('c');
  const std::string export_hash_3 = hex_repeat('d');
  const std::string export_hash_4 = hex_repeat('e');
  const std::string partial_hash_1 = hex_repeat('f');
  const std::string partial_hash_2 = hex_repeat('1');
  const std::string all_whitelist_hash = hex_repeat('2');
  const std::string all_export_hash = hex_repeat('3');

  std::string whitelist_sign;
  std::string export_sign_1;
  std::string export_sign_2;
  std::string partial_sign_1;
  std::string partial_sign_2;
  std::string all_whitelist_sign;
  std::string all_export_sign;
  CHECK_OR_FAIL(encrypt_utils::BuildApproveSign(show_key_pair.private_key, whitelist_hash,
                                                whitelist_sign, encrypt_error),
                "failed to build whitelist approve sign: " + encrypt_error);
  CHECK_OR_FAIL(encrypt_utils::BuildApproveSign(show_key_pair.private_key, export_hash_1,
                                                export_sign_1, encrypt_error),
                "failed to build export approve sign 1: " + encrypt_error);
  CHECK_OR_FAIL(encrypt_utils::BuildApproveSign(show_key_pair.private_key, export_hash_2,
                                                export_sign_2, encrypt_error),
                "failed to build export approve sign 2: " + encrypt_error);
  CHECK_OR_FAIL(encrypt_utils::BuildApproveSign(show_key_pair.private_key, partial_hash_1,
                                                partial_sign_1, encrypt_error),
                "failed to build partial approve sign 1: " + encrypt_error);
  CHECK_OR_FAIL(encrypt_utils::BuildApproveSign(show_key_pair.private_key, partial_hash_2,
                                                partial_sign_2, encrypt_error),
                "failed to build partial approve sign 2: " + encrypt_error);
  CHECK_OR_FAIL(encrypt_utils::BuildApproveSign(show_key_pair.private_key, all_whitelist_hash,
                                                all_whitelist_sign, encrypt_error),
                "failed to build all whitelist approve sign: " + encrypt_error);
  CHECK_OR_FAIL(encrypt_utils::BuildApproveSign(show_key_pair.private_key, all_export_hash,
                                                all_export_sign, encrypt_error),
                "failed to build all export approve sign: " + encrypt_error);

  MiniHttpServer server(
      {MakeInstanceDetailResponse("inst-force", "删除测试 force", 3, "user-delete-force"),
       MakeInstanceDetailResponse("inst-success", "删除测试 success", 3, "user-delete-success",
                                  "{\"trammel_domain_id\":\"501\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-nonrunning-force", "删除测试 nonrunning force", 1,
                                  "user-delete-nonrunning-force",
                                  "{\"trammel_domain_id\":\"601\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-nonrunning-confirm", "删除测试 nonrunning confirm", 1,
                                  "user-delete-nonrunning-confirm",
                                  "{\"trammel_domain_id\":\"602\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-remote-running", "删除测试 remote running", 3,
                                  "user-delete-remote-running", "{\"trammel_domain_id\":\"701\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeBackendErrorResponse(500, 500, "detail failed"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-force-resolve-fail", "删除测试 force resolve fail", 3,
                                  "user-delete-force-resolve-fail",
                                  "{\"trammel_domain_id\":\"1001\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-force-trammel-fail", "删除测试 force trammel fail", 3,
                                  "user-delete-force-trammel-fail",
                                  "{\"trammel_domain_id\":\"1002\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-force-unmount-fail", "删除测试 force unmount fail", 3,
                                  "user-delete-force-unmount-fail",
                                  "{\"trammel_domain_id\":\"1003\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-force-format-fail", "删除测试 force format fail", 3,
                                  "user-delete-force-format-fail",
                                  "{\"trammel_domain_id\":\"1004\"}"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-strict-resolve-fail", "删除测试 strict resolve fail", 3,
                                  "user-delete-strict-resolve-fail",
                                  "{\"trammel_domain_id\":\"1005\"}"),
       {200,
        "{\"resultCode\":200,\"resultDesc\":\"OK\",\"data\":{\"instanceCode\":\"inst-create-"
        "valid\"}}"},
       MakeInstanceDetailResponse("inst-start-success", "启动测试 success", 1, "user-start-success",
                                  "", start_success_key),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceDetailResponse("inst-start-success", "启动测试 success", 1, "user-start-success",
                                  "", start_success_key),
       MakeBackendErrorResponse(500, 500, "detail failed"),
       MakeInstanceDetailResponse("inst-start-missing-key", "启动测试 missing key", 1,
                                  "user-start-missing-key"),
       MakeInstanceDetailResponse("inst-start-creator-empty", "启动测试 creator empty", 1,
                                  "user-start-creator-empty", "", start_creator_missing_key),
       MakeDomainDetailResponse("domain-smoke", "domain-owner-start-creator-empty"),
       {200, "{\"resultCode\":200,\"resultDesc\":\"OK\"}"},
       MakeInstanceApplyCreateResponse("apply-export-create", {{"file-export-1", "report.txt"},
                                                               {"file-export-2", "result.csv"}}),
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
        "\"applyTime\":\"2026-04-01T12:13:01.000+08:00\"}]}"},
       MakeInstanceDetailResponse("inst-show-whitelist", "展示测试 whitelist", 3,
                                  "user-show-whitelist", "{\"trammel_domain_id\":\"2101\"}"),
       MakeInstanceApplyListResponse(
           "apply-white-auto", "inst-show-whitelist", "展示测试 whitelist", "user-show-whitelist",
           {{"white-file-1", "white-app", 4096, 1}}, "2026-04-02T10:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse("apply-white-auto",
                                      {{"white-file-1", "white-app", whitelist_hash, 4096, 1,
                                        whitelist_sign, "2026-04-02T10:01:00.000+08:00", ""}}),
       MakeInstanceApplyFilesResponse("apply-white-auto",
                                      {{"white-file-1", "white-app", whitelist_hash, 4096, 1,
                                        whitelist_sign, "2026-04-02T10:01:00.000+08:00", ""}}),
       MakeInstanceDetailResponse("inst-show-whitelist", "展示测试 whitelist", 3,
                                  "user-show-whitelist", "{\"trammel_domain_id\":\"2101\"}"),
       MakeInstanceApplyListResponse(
           "apply-white-auto", "inst-show-whitelist", "展示测试 whitelist", "user-show-whitelist",
           {{"white-file-1", "white-app", 4096, 1}}, "2026-04-02T10:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse("apply-white-auto",
                                      {{"white-file-1", "white-app", whitelist_hash, 4096, 1,
                                        whitelist_sign, "2026-04-02T10:01:00.000+08:00", ""}}),
       MakeInstanceApplyFilesResponse("apply-white-auto",
                                      {{"white-file-1", "white-app", whitelist_hash, 4096, 1,
                                        whitelist_sign, "2026-04-02T10:01:00.000+08:00", ""}}),
       MakeInstanceDetailResponse("inst-show-export-mixed", "展示测试 export mixed", 3,
                                  "user-show-export-mixed"),
       MakeInstanceApplyListResponse("apply-export-auto", "inst-show-export-mixed",
                                     "展示测试 export mixed", "user-show-export-mixed",
                                     {{"export-file-1", "export-1.txt", 100, 1},
                                      {"export-file-2", "export-2.txt", 200, 1},
                                      {"export-file-3", "export-3.txt", 300, 0},
                                      {"export-file-4", "export-4.txt", 400, 2}},
                                     "2026-04-02T11:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse(
           "apply-export-auto",
           {{"export-file-1", "export-1.txt", export_hash_1, 100, 1, export_sign_1,
             "2026-04-02T11:01:00.000+08:00", ""},
            {"export-file-2", "export-2.txt", export_hash_2, 200, 1, export_sign_2,
             "2026-04-02T11:01:01.000+08:00", ""},
            {"export-file-3", "export-3.txt", export_hash_3, 300, 0, "", "", ""},
            {"export-file-4", "export-4.txt", export_hash_4, 400, 2, "", "", "rejected"}}),
       MakeInstanceApplyFilesResponse(
           "apply-export-auto",
           {{"export-file-1", "export-1.txt", export_hash_1, 100, 1, export_sign_1,
             "2026-04-02T11:01:00.000+08:00", ""},
            {"export-file-2", "export-2.txt", export_hash_2, 200, 1, export_sign_2,
             "2026-04-02T11:01:01.000+08:00", ""},
            {"export-file-3", "export-3.txt", export_hash_3, 300, 0, "", "", ""},
            {"export-file-4", "export-4.txt", export_hash_4, 400, 2, "", "", "rejected"}}),
       MakeInstanceDetailResponse("inst-show-export-mixed", "展示测试 export mixed", 3,
                                  "user-show-export-mixed"),
       MakeInstanceApplyListResponse("apply-export-auto", "inst-show-export-mixed",
                                     "展示测试 export mixed", "user-show-export-mixed",
                                     {{"export-file-1", "export-1.txt", 100, 1},
                                      {"export-file-2", "export-2.txt", 200, 1},
                                      {"export-file-3", "export-3.txt", 300, 0},
                                      {"export-file-4", "export-4.txt", 400, 2}},
                                     "2026-04-02T11:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse(
           "apply-export-auto",
           {{"export-file-1", "export-1.txt", export_hash_1, 100, 1, export_sign_1,
             "2026-04-02T11:01:00.000+08:00", ""},
            {"export-file-2", "export-2.txt", export_hash_2, 200, 1, export_sign_2,
             "2026-04-02T11:01:01.000+08:00", ""},
            {"export-file-3", "export-3.txt", export_hash_3, 300, 0, "", "", ""},
            {"export-file-4", "export-4.txt", export_hash_4, 400, 2, "", "", "rejected"}}),
       MakeInstanceApplyFilesResponse(
           "apply-export-auto",
           {{"export-file-1", "export-1.txt", export_hash_1, 100, 1, export_sign_1,
             "2026-04-02T11:01:00.000+08:00", ""},
            {"export-file-2", "export-2.txt", export_hash_2, 200, 1, export_sign_2,
             "2026-04-02T11:01:01.000+08:00", ""},
            {"export-file-3", "export-3.txt", export_hash_3, 300, 0, "", "", ""},
            {"export-file-4", "export-4.txt", export_hash_4, 400, 2, "", "", "rejected"}}),
       MakeInstanceDetailResponse("inst-show-export-partial", "展示测试 export partial", 3,
                                  "user-show-export-partial"),
       MakeInstanceApplyListResponse("apply-export-partial", "inst-show-export-partial",
                                     "展示测试 export partial", "user-show-export-partial",
                                     {{"partial-file-1", "partial-1.txt", 111, 1},
                                      {"partial-file-2", "partial-2.txt", 222, 1}},
                                     "2026-04-02T12:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse("apply-export-partial",
                                      {{"partial-file-1", "partial-1.txt", partial_hash_1, 111, 1,
                                        partial_sign_1, "2026-04-02T12:01:00.000+08:00", ""},
                                       {"partial-file-2", "partial-2.txt", partial_hash_2, 222, 1,
                                        partial_sign_2, "2026-04-02T12:01:01.000+08:00", ""}}),
       MakeInstanceApplyFilesResponse("apply-export-partial",
                                      {{"partial-file-1", "partial-1.txt", partial_hash_1, 111, 1,
                                        partial_sign_1, "2026-04-02T12:01:00.000+08:00", ""},
                                       {"partial-file-2", "partial-2.txt", partial_hash_2, 222, 1,
                                        partial_sign_2, "2026-04-02T12:01:01.000+08:00", ""}}),
       MakeInstanceDetailResponse("inst-show-export-partial", "展示测试 export partial", 3,
                                  "user-show-export-partial"),
       MakeInstanceApplyListResponse("apply-export-partial", "inst-show-export-partial",
                                     "展示测试 export partial", "user-show-export-partial",
                                     {{"partial-file-1", "partial-1.txt", 111, 1},
                                      {"partial-file-2", "partial-2.txt", 222, 1}},
                                     "2026-04-02T12:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse("apply-export-partial",
                                      {{"partial-file-1", "partial-1.txt", partial_hash_1, 111, 1,
                                        partial_sign_1, "2026-04-02T12:01:00.000+08:00", ""},
                                       {"partial-file-2", "partial-2.txt", partial_hash_2, 222, 1,
                                        partial_sign_2, "2026-04-02T12:01:01.000+08:00", ""}}),
       MakeInstanceApplyFilesResponse("apply-export-partial",
                                      {{"partial-file-1", "partial-1.txt", partial_hash_1, 111, 1,
                                        partial_sign_1, "2026-04-02T12:01:00.000+08:00", ""},
                                       {"partial-file-2", "partial-2.txt", partial_hash_2, 222, 1,
                                        partial_sign_2, "2026-04-02T12:01:01.000+08:00", ""}}),
       MakeInstanceDetailResponse("inst-show-info", "展示测试 info", 3, "user-show-info"),
       MakeInstanceDetailResponse("inst-show-all", "展示测试 all", 3, "user-show-all",
                                  "{\"trammel_domain_id\":\"2201\"}"),
       MakeInstanceApplyListResponse(
           "apply-white-all", "inst-show-all", "展示测试 all", "user-show-all",
           {{"white-all-file", "white-all-app", 5120, 1}}, "2026-04-02T13:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse(
           "apply-white-all", {{"white-all-file", "white-all-app", all_whitelist_hash, 5120, 1,
                                all_whitelist_sign, "2026-04-02T13:01:00.000+08:00", ""}}),
       MakeInstanceApplyFilesResponse(
           "apply-white-all", {{"white-all-file", "white-all-app", all_whitelist_hash, 5120, 1,
                                all_whitelist_sign, "2026-04-02T13:01:00.000+08:00", ""}}),
       MakeInstanceApplyListResponse(
           "apply-export-all", "inst-show-all", "展示测试 all", "user-show-all",
           {{"export-all-file", "export-all.txt", 4096, 1}}, "2026-04-02T13:02:00.000+08:00"),
       MakeInstanceApplyFilesResponse(
           "apply-export-all", {{"export-all-file", "export-all.txt", all_export_hash, 4096, 1,
                                 all_export_sign, "2026-04-02T13:03:00.000+08:00", ""}}),
       MakeInstanceApplyFilesResponse(
           "apply-export-all", {{"export-all-file", "export-all.txt", all_export_hash, 4096, 1,
                                 all_export_sign, "2026-04-02T13:03:00.000+08:00", ""}}),
       MakeInstanceDetailResponse("inst-show-arrears-info", "展示测试 arrears info", 3,
                                  "user-show-arrears-info"),
       MakeInstanceDetailResponse("inst-show-whitelist-fail", "展示测试 whitelist fail", 3,
                                  "user-show-whitelist-fail"),
       MakeInstanceApplyListResponse("apply-white-fail", "inst-show-whitelist-fail",
                                     "展示测试 whitelist fail", "user-show-whitelist-fail",
                                     {{"white-fail-file", "white-fail-app", 2048, 1}},
                                     "2026-04-02T14:00:00.000+08:00"),
       MakeInstanceApplyFilesResponse(
           "apply-white-fail", {{"white-fail-file", "white-fail-app", whitelist_hash, 2048, 1,
                                 whitelist_sign, "2026-04-02T14:01:00.000+08:00", ""}}),
       MakeInstanceApplyFilesResponse(
           "apply-white-fail", {{"white-fail-file", "white-fail-app", whitelist_hash, 2048, 1,
                                 whitelist_sign, "2026-04-02T14:01:00.000+08:00", ""}})});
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
    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureParserOutput({"dv", "instance", "delete", "--help"}, &rc);

    CHECK_OR_FAIL(rc == 0, "instance delete help should return 0");
    CHECK_OR_FAIL(output.find("本地清理失败时仍删除实例并告警") != std::string::npos,
                  "instance delete help should describe best-effort --force behavior");
    CHECK_OR_FAIL(output.find("实例记录仍会删除，并输出残留警告") != std::string::npos,
                  "instance delete help should describe residual warning behavior");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "instance delete help should not call backend");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "sentry error smoke fixture should prepare HOME");

    std::vector<PlannedResponse> sentry_responses(8);
    MiniHttpServer sentry_server(std::move(sentry_responses));
    CHECK_OR_FAIL(sentry_server.ok(), "sentry mini http server should start");

    const std::string base_url = sentry_server.BaseUrl();
    const std::string sentry_dsn =
        "http://test-key@" + base_url.substr(std::string("http://").size()) + "/20";
    ScopedEnvVar sentry_dsn_var("DV_TEST_SENTRY_DSN", sentry_dsn);

    ScopedOutputCapture capture;
    output::PrintError("显式错误 smoke");
    CHECK_OR_FAIL(capture.str().find("错误: 显式错误 smoke") != std::string::npos,
                  "PrintError should keep console output");

    sentry_client::Shutdown();

    CHECK_OR_FAIL(HasSentryEnvelope(sentry_server.requests(), "[ERROR] 显式错误 smoke"),
                  "PrintError should send an error envelope");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "sentry warning smoke fixture should prepare HOME");

    std::vector<PlannedResponse> sentry_responses(8);
    MiniHttpServer sentry_server(std::move(sentry_responses));
    CHECK_OR_FAIL(sentry_server.ok(), "sentry mini http server should start");

    const std::string base_url = sentry_server.BaseUrl();
    const std::string sentry_dsn =
        "http://test-key@" + base_url.substr(std::string("http://").size()) + "/20";
    ScopedEnvVar sentry_dsn_var("DV_TEST_SENTRY_DSN", sentry_dsn);

    ScopedOutputCapture capture;
    output::PrintWarning("显式警告 smoke");
    CHECK_OR_FAIL(capture.str().find("警告: 显式警告 smoke") != std::string::npos,
                  "PrintWarning should keep console output");

    sentry_client::Shutdown();

    CHECK_OR_FAIL(HasSentryEnvelope(sentry_server.requests(), "[WARNING] 显式警告 smoke"),
                  "PrintWarning should send a warning envelope");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "direct stderr sentry smoke fixture should prepare HOME");

    std::vector<PlannedResponse> sentry_responses(8);
    MiniHttpServer sentry_server(std::move(sentry_responses));
    CHECK_OR_FAIL(sentry_server.ok(), "sentry mini http server should start");

    const std::string base_url = sentry_server.BaseUrl();
    const std::string sentry_dsn =
        "http://test-key@" + base_url.substr(std::string("http://").size()) + "/20";
    ScopedEnvVar sentry_dsn_var("DV_TEST_SENTRY_DSN", sentry_dsn);

    const std::filesystem::path missing_source =
        std::filesystem::path(fixture.home) / "missing-source.txt";
    const std::filesystem::path copied_target =
        std::filesystem::path(fixture.home) / "copied" / "target.txt";

    ScopedOutputCapture capture;
    const int copy_rc = encrypt_utils::CopyFile(missing_source.string(), copied_target.string());
    CHECK_OR_FAIL(copy_rc == 1, "CopyFile should fail for a missing source");
    CHECK_OR_FAIL(capture.str().find("File copy error:") != std::string::npos,
                  "CopyFile failure should keep direct stderr output");

    sentry_client::Shutdown();

    CHECK_OR_FAIL(HasSentryEnvelope(sentry_server.requests(), "[ERROR] File copy error:"),
                  "direct stderr error should send an error envelope");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "disabled sentry smoke fixture should prepare HOME");

    std::vector<PlannedResponse> sentry_responses(1);
    MiniHttpServer sentry_server(std::move(sentry_responses));
    CHECK_OR_FAIL(sentry_server.ok(), "sentry mini http server should start");
    ScopedEnvVar sentry_dsn_var("DV_TEST_SENTRY_DSN", "");

    ScopedOutputCapture capture;
    output::PrintError("未配置 dsn 的错误");
    CHECK_OR_FAIL(capture.str().find("错误: 未配置 dsn 的错误") != std::string::npos,
                  "PrintError without DSN should still print to console");

    sentry_client::Shutdown();

    CHECK_OR_FAIL(sentry_server.requests().empty(),
                  "PrintError without DSN should not send Sentry requests");
  }

  {
    int rc = 0;
    const std::string db_help = CaptureParserOutput({"dv", "db", "--help"}, &rc);
    CHECK_OR_FAIL(rc == 0, "db help should return 0");
    CHECK_OR_FAIL(db_help.find("sentry-test") == std::string::npos,
                  "db help should not mention sentry-test");

    const std::string output = CaptureParserOutput({"dv", "db", "sentry-test"}, &rc);
    CHECK_OR_FAIL(rc == 2, "db sentry-test should now be treated as an invalid action");
    CHECK_OR_FAIL(output.find("未知操作: sentry-test") != std::string::npos,
                  "db sentry-test should be removed from command dispatch");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture("user-delete-force", "token-delete-force",
                          MakeDeleteInstance("inst-force", "user-delete-force", "/mnt/delete-force",
                                             "删除测试 force", "运行中")),
        "force delete fixture should seed");

    int resolve_calls = 0;
    int unmount_calls = 0;
    int format_calls = 0;
    int trammel_calls = 0;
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
    hooks.remove_trammel_domain = [&](int, std::string& error) {
      ++trammel_calls;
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
    CHECK_OR_FAIL(trammel_calls == 0, "force delete mismatch should not remove trammel domain");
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
    CHECK_OR_FAIL(
        SeedDeleteFixture("user-delete-success", "token-delete-success",
                          MakeDeleteInstance("inst-success", "user-delete-success",
                                             "/mnt/delete-success", "删除测试 success", "运行中")),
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
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("trammel:" + std::to_string(domain_id));
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-success");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "y\n/dev/mock-success\n", &rc);

    CHECK_OR_FAIL(rc == 0, "successful delete should return 0");
    CHECK_OR_FAIL(calls.size() == 3,
                  "successful delete should remove trammel domain, unmount, then format");
    CHECK_OR_FAIL(calls[0] == "trammel:501",
                  "successful delete should remove expected trammel domain");
    CHECK_OR_FAIL(calls[1] == "umount:/mnt/delete-success",
                  "successful delete should unmount expected mount point");
    CHECK_OR_FAIL(calls[2] == "mkfs:/dev/mock-success",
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
    CHECK_OR_FAIL(SeedDeleteFixture(
                      "user-delete-nonrunning-force", "token-delete-nonrunning-force",
                      MakeDeleteInstance("inst-nonrunning-force", "user-delete-nonrunning-force",
                                         "/mnt/nonrunning-force", "删除测试 nonrunning force",
                                         "已授权", "{\"trammel_domain_id\":\"800\"}")),
                  "non-running force delete fixture should seed");

    int resolve_calls = 0;
    int unmount_calls = 0;
    int format_calls = 0;
    int trammel_calls = 0;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string&,
                                      instance_commands::internal::DeleteFormatTarget&,
                                      std::string& error) {
      ++resolve_calls;
      error.clear();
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
    hooks.remove_trammel_domain = [&](int, std::string& error) {
      ++trammel_calls;
      error.clear();
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-nonrunning-force");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 0, "non-running force delete should return 0");
    CHECK_OR_FAIL(resolve_calls == 0, "non-running force delete should skip format target");
    CHECK_OR_FAIL(unmount_calls == 0, "non-running force delete should not unmount");
    CHECK_OR_FAIL(format_calls == 0, "non-running force delete should not format");
    CHECK_OR_FAIL(trammel_calls == 0, "non-running force delete should not remove trammel domain");
    CHECK_OR_FAIL(output.find("确认删除实例") == std::string::npos,
                  "non-running force delete should skip normal confirmation");
    CHECK_OR_FAIL(output.find("请输入以下设备路径以确认格式化") == std::string::npos,
                  "non-running force delete should not prompt for device path");
    CHECK_OR_FAIL(output.find("未格式化对应磁盘。") != std::string::npos,
                  "non-running force delete should report non-destructive delete");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after non-running force delete");
    CHECK_OR_FAIL(!db.GetDomainInstance("inst-nonrunning-force"),
                  "non-running force delete should remove instance from local database");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture(
            "user-delete-nonrunning-confirm", "token-delete-nonrunning-confirm",
            MakeDeleteInstance("inst-nonrunning-confirm", "user-delete-nonrunning-confirm",
                               "/mnt/nonrunning-confirm", "删除测试 nonrunning confirm", "待审核",
                               "{\"trammel_domain_id\":\"801\"}")),
        "non-running confirm delete fixture should seed");

    int resolve_calls = 0;
    int unmount_calls = 0;
    int format_calls = 0;
    int trammel_calls = 0;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string&,
                                      instance_commands::internal::DeleteFormatTarget&,
                                      std::string& error) {
      ++resolve_calls;
      error.clear();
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
    hooks.remove_trammel_domain = [&](int, std::string& error) {
      ++trammel_calls;
      error.clear();
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-nonrunning-confirm");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "y\n", &rc);

    CHECK_OR_FAIL(rc == 0, "non-running delete with confirmation should return 0");
    CHECK_OR_FAIL(resolve_calls == 0, "non-running delete should skip format target");
    CHECK_OR_FAIL(unmount_calls == 0, "non-running delete should not unmount");
    CHECK_OR_FAIL(format_calls == 0, "non-running delete should not format");
    CHECK_OR_FAIL(trammel_calls == 0, "non-running delete should not remove trammel domain");
    CHECK_OR_FAIL(
        output.find("确认删除实例 \"删除测试 nonrunning confirm\"？") != std::string::npos,
        "non-running delete should prompt for normal confirmation");
    CHECK_OR_FAIL(output.find("请输入以下设备路径以确认格式化") == std::string::npos,
                  "non-running delete should not prompt for device path");
    CHECK_OR_FAIL(output.find("未格式化对应磁盘。") != std::string::npos,
                  "non-running delete should report non-destructive delete");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture(
            "user-delete-remote-running", "token-delete-remote-running",
            MakeDeleteInstance("inst-remote-running", "user-delete-remote-running",
                               "/mnt/remote-running", "删除测试 remote running", "已授权")),
        "remote running delete fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string& instance_disk_path,
                                      instance_commands::internal::DeleteFormatTarget& target,
                                      std::string& error) {
      error.clear();
      target.resolved_path = instance_disk_path;
      target.mount_point = "/mnt/remote-running";
      target.mount_source = "/dev/mock-remote-running";
      target.device_path = "/dev/mock-remote-running";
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
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("trammel:" + std::to_string(domain_id));
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-remote-running");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "/dev/mock-remote-running\n", &rc);

    CHECK_OR_FAIL(rc == 0, "remote running delete should return 0");
    CHECK_OR_FAIL(calls.size() == 3, "remote running delete should execute formatting flow");
    CHECK_OR_FAIL(calls[0] == "trammel:701",
                  "remote running delete should use trammel id from backend detail");
    CHECK_OR_FAIL(calls[1] == "umount:/mnt/remote-running",
                  "remote running delete should unmount expected mount point");
    CHECK_OR_FAIL(calls[2] == "mkfs:/dev/mock-remote-running",
                  "remote running delete should format expected device");
    CHECK_OR_FAIL(output.find("确认删除实例") == std::string::npos,
                  "remote running delete should skip normal confirmation with force");
    CHECK_OR_FAIL(output.find("请输入以下设备路径以确认格式化") != std::string::npos,
                  "remote running delete should prompt for device path");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture("user-delete-detail-fallback", "token-delete-detail-fallback",
                          MakeDeleteInstance("inst-detail-fallback", "user-delete-detail-fallback",
                                             "/mnt/detail-fallback", "删除测试 detail fallback",
                                             "运行中", "{\"trammel_domain_id\":\"901\"}")),
        "detail fallback delete fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string& instance_disk_path,
                                      instance_commands::internal::DeleteFormatTarget& target,
                                      std::string& error) {
      error.clear();
      target.resolved_path = instance_disk_path;
      target.mount_point = "/mnt/detail-fallback";
      target.mount_source = "/dev/mock-detail-fallback";
      target.device_path = "/dev/mock-detail-fallback";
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
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("trammel:" + std::to_string(domain_id));
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-detail-fallback");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "/dev/mock-detail-fallback\n", &rc);

    CHECK_OR_FAIL(rc == 0, "detail fallback delete should return 0");
    CHECK_OR_FAIL(calls.size() == 3, "detail fallback delete should execute formatting flow");
    CHECK_OR_FAIL(calls[0] == "trammel:901",
                  "detail fallback delete should use local trammel id after detail failure");
    CHECK_OR_FAIL(calls[1] == "umount:/mnt/detail-fallback",
                  "detail fallback delete should unmount expected mount point");
    CHECK_OR_FAIL(calls[2] == "mkfs:/dev/mock-detail-fallback",
                  "detail fallback delete should format expected device");
    CHECK_OR_FAIL(
        output.find("调用 /api/instance/detail 失败，使用本地实例缓存: inst-detail-fallback: "
                    "detail failed") != std::string::npos,
        "detail fallback delete should warn and use local status");
    CHECK_OR_FAIL(output.find("请输入以下设备路径以确认格式化") != std::string::npos,
                  "detail fallback delete should still prompt for device path");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture(
            "user-delete-force-resolve-fail", "token-delete-force-resolve-fail",
            MakeDeleteInstance("inst-force-resolve-fail", "user-delete-force-resolve-fail",
                               "/mnt/delete-force-resolve-fail", "删除测试 force resolve fail",
                               "运行中", "{\"trammel_domain_id\":\"1001\"}")),
        "force resolve-fail delete fixture should seed");

    int resolve_calls = 0;
    int unmount_calls = 0;
    int format_calls = 0;
    int trammel_calls = 0;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string&,
                                      instance_commands::internal::DeleteFormatTarget&,
                                      std::string& error) {
      ++resolve_calls;
      error = "实例磁盘路径为空";
      return false;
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
    hooks.remove_trammel_domain = [&](int, std::string& error) {
      ++trammel_calls;
      error.clear();
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-force-resolve-fail");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 0, "force resolve-fail delete should return 0");
    CHECK_OR_FAIL(resolve_calls == 1,
                  "force resolve-fail delete should attempt format target resolution");
    CHECK_OR_FAIL(trammel_calls == 1,
                  "force resolve-fail delete should still try to remove trammel domain");
    CHECK_OR_FAIL(unmount_calls == 0, "force resolve-fail delete should skip unmount");
    CHECK_OR_FAIL(format_calls == 0, "force resolve-fail delete should skip format");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 2,
                  "force resolve-fail delete should still call detail and delete APIs");
    CHECK_OR_FAIL(server.requests()[request_count_before].target == "/api/instance/detail",
                  "force resolve-fail delete should fetch instance detail first");
    CHECK_OR_FAIL(server.requests()[request_count_before + 1].target == "/api/instance/delete",
                  "force resolve-fail delete should still call delete API");
    CHECK_OR_FAIL(
        output.find("安全域实例 \"删除测试 force resolve fail\" 已删除。") != std::string::npos,
        "force resolve-fail delete should report success");
    CHECK_OR_FAIL(output.find("实例已删除，但本地清理未完成。") != std::string::npos,
                  "force resolve-fail delete should warn about incomplete cleanup");
    CHECK_OR_FAIL(output.find("无法确认待格式化设备，本地磁盘未清理。原因: 实例磁盘路径为空") !=
                      std::string::npos,
                  "force resolve-fail delete should explain skipped disk cleanup");
    CHECK_OR_FAIL(output.find("请输入以下设备路径以确认格式化") == std::string::npos,
                  "force resolve-fail delete should skip device confirmation");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after force resolve-fail delete");
    CHECK_OR_FAIL(!db.GetDomainInstance("inst-force-resolve-fail"),
                  "force resolve-fail delete should remove instance from local database");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture(
            "user-delete-force-trammel-fail", "token-delete-force-trammel-fail",
            MakeDeleteInstance("inst-force-trammel-fail", "user-delete-force-trammel-fail",
                               "/mnt/delete-force-trammel-fail", "删除测试 force trammel fail",
                               "运行中", "{\"trammel_domain_id\":\"1002\"}")),
        "force trammel-fail delete fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string& instance_disk_path,
                                      instance_commands::internal::DeleteFormatTarget& target,
                                      std::string& error) {
      error.clear();
      target.resolved_path = instance_disk_path;
      target.mount_point = "/mnt/delete-force-trammel-fail";
      target.mount_source = "/dev/mock-trammel-fail";
      target.device_path = "/dev/mock-trammel-fail";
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
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      calls.push_back("trammel:" + std::to_string(domain_id));
      error = "mock trammel fail";
      return false;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-force-trammel-fail");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "/dev/mock-trammel-fail\n", &rc);

    CHECK_OR_FAIL(rc == 0, "force trammel-fail delete should return 0");
    CHECK_OR_FAIL(calls.size() == 3,
                  "force trammel-fail delete should continue unmount/format after trammel failure");
    CHECK_OR_FAIL(calls[0] == "trammel:1002",
                  "force trammel-fail delete should try the expected trammel domain");
    CHECK_OR_FAIL(calls[1] == "umount:/mnt/delete-force-trammel-fail",
                  "force trammel-fail delete should still unmount");
    CHECK_OR_FAIL(calls[2] == "mkfs:/dev/mock-trammel-fail",
                  "force trammel-fail delete should still format");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 2,
                  "force trammel-fail delete should still call detail and delete APIs");
    CHECK_OR_FAIL(output.find("已格式化为 ext4。") != std::string::npos,
                  "force trammel-fail delete should still report formatted device");
    CHECK_OR_FAIL(output.find("实例已删除，但本地清理未完成。") != std::string::npos,
                  "force trammel-fail delete should warn about incomplete cleanup");
    CHECK_OR_FAIL(output.find("内核安全域未完全清理。原因: mock trammel fail") != std::string::npos,
                  "force trammel-fail delete should explain kernel cleanup failure");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after force trammel-fail delete");
    CHECK_OR_FAIL(!db.GetDomainInstance("inst-force-trammel-fail"),
                  "force trammel-fail delete should remove instance from local database");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture(
            "user-delete-force-unmount-fail", "token-delete-force-unmount-fail",
            MakeDeleteInstance("inst-force-unmount-fail", "user-delete-force-unmount-fail",
                               "/mnt/delete-force-unmount-fail", "删除测试 force unmount fail",
                               "运行中", "{\"trammel_domain_id\":\"1003\"}")),
        "force unmount-fail delete fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string& instance_disk_path,
                                      instance_commands::internal::DeleteFormatTarget& target,
                                      std::string& error) {
      error.clear();
      target.resolved_path = instance_disk_path;
      target.mount_point = "/mnt/delete-force-unmount-fail";
      target.mount_source = "/dev/mock-unmount-fail";
      target.device_path = "/dev/mock-unmount-fail";
      return true;
    };
    hooks.unmount_mount_point = [&](const std::string& mount_point, std::string& error) {
      calls.push_back("umount:" + mount_point);
      error = "mock umount fail";
      return false;
    };
    hooks.format_device_ext4 = [&](const std::string& device_path, std::string& error) {
      error.clear();
      calls.push_back("mkfs:" + device_path);
      return true;
    };
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("trammel:" + std::to_string(domain_id));
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-force-unmount-fail");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "/dev/mock-unmount-fail\n", &rc);

    CHECK_OR_FAIL(rc == 0, "force unmount-fail delete should return 0");
    CHECK_OR_FAIL(calls.size() == 2,
                  "force unmount-fail delete should skip format after unmount failure");
    CHECK_OR_FAIL(calls[0] == "trammel:1003",
                  "force unmount-fail delete should remove expected trammel domain");
    CHECK_OR_FAIL(calls[1] == "umount:/mnt/delete-force-unmount-fail",
                  "force unmount-fail delete should try expected unmount");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 2,
                  "force unmount-fail delete should still call detail and delete APIs");
    CHECK_OR_FAIL(
        output.find("安全域实例 \"删除测试 force unmount fail\" 已删除。") != std::string::npos,
        "force unmount-fail delete should report success");
    CHECK_OR_FAIL(output.find("实例已删除，但本地清理未完成。") != std::string::npos,
                  "force unmount-fail delete should warn about incomplete cleanup");
    CHECK_OR_FAIL(
        output.find("挂载点未卸载，已跳过格式化。原因: mock umount fail") != std::string::npos,
        "force unmount-fail delete should explain skipped format");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after force unmount-fail delete");
    CHECK_OR_FAIL(!db.GetDomainInstance("inst-force-unmount-fail"),
                  "force unmount-fail delete should remove instance from local database");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture(
            "user-delete-force-format-fail", "token-delete-force-format-fail",
            MakeDeleteInstance("inst-force-format-fail", "user-delete-force-format-fail",
                               "/mnt/delete-force-format-fail", "删除测试 force format fail",
                               "运行中", "{\"trammel_domain_id\":\"1004\"}")),
        "force format-fail delete fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string& instance_disk_path,
                                      instance_commands::internal::DeleteFormatTarget& target,
                                      std::string& error) {
      error.clear();
      target.resolved_path = instance_disk_path;
      target.mount_point = "/mnt/delete-force-format-fail";
      target.mount_source = "/dev/mock-format-fail";
      target.device_path = "/dev/mock-format-fail";
      return true;
    };
    hooks.unmount_mount_point = [&](const std::string& mount_point, std::string& error) {
      error.clear();
      calls.push_back("umount:" + mount_point);
      return true;
    };
    hooks.format_device_ext4 = [&](const std::string& device_path, std::string& error) {
      calls.push_back("mkfs:" + device_path);
      error = "mock mkfs fail";
      return false;
    };
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("trammel:" + std::to_string(domain_id));
      return true;
    };
    ScopedDeleteFormatHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-force-format-fail");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "/dev/mock-format-fail\n", &rc);

    CHECK_OR_FAIL(rc == 0, "force format-fail delete should return 0");
    CHECK_OR_FAIL(calls.size() == 3,
                  "force format-fail delete should try format after successful unmount");
    CHECK_OR_FAIL(calls[0] == "trammel:1004",
                  "force format-fail delete should remove expected trammel domain");
    CHECK_OR_FAIL(calls[1] == "umount:/mnt/delete-force-format-fail",
                  "force format-fail delete should unmount expected mount point");
    CHECK_OR_FAIL(calls[2] == "mkfs:/dev/mock-format-fail",
                  "force format-fail delete should try expected format");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 2,
                  "force format-fail delete should still call detail and delete APIs");
    CHECK_OR_FAIL(
        output.find("安全域实例 \"删除测试 force format fail\" 已删除。") != std::string::npos,
        "force format-fail delete should report success");
    CHECK_OR_FAIL(output.find("实例已删除，但本地清理未完成。") != std::string::npos,
                  "force format-fail delete should warn about incomplete cleanup");
    CHECK_OR_FAIL(output.find("格式化实例磁盘分区失败，磁盘未格式化。原因: mock mkfs fail") !=
                      std::string::npos,
                  "force format-fail delete should explain formatting failure");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after force format-fail delete");
    CHECK_OR_FAIL(!db.GetDomainInstance("inst-force-format-fail"),
                  "force format-fail delete should remove instance from local database");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedDeleteFixture(
            "user-delete-strict-resolve-fail", "token-delete-strict-resolve-fail",
            MakeDeleteInstance("inst-strict-resolve-fail", "user-delete-strict-resolve-fail",
                               "/mnt/delete-strict-resolve-fail", "删除测试 strict resolve fail",
                               "运行中", "{\"trammel_domain_id\":\"1005\"}")),
        "strict resolve-fail delete fixture should seed");

    int resolve_calls = 0;
    int trammel_calls = 0;
    int unmount_calls = 0;
    int format_calls = 0;
    instance_commands::internal::DeleteFormatHooks hooks;
    hooks.resolve_format_target = [&](const std::string&,
                                      instance_commands::internal::DeleteFormatTarget&,
                                      std::string& error) {
      ++resolve_calls;
      error = "实例磁盘路径为空";
      return false;
    };
    hooks.remove_trammel_domain = [&](int, std::string& error) {
      ++trammel_calls;
      error.clear();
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

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.positional_args.push_back("inst-strict-resolve-fail");
    int rc = 0;
    const std::string output = CaptureDeleteOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 1, "strict resolve-fail delete should return 1");
    CHECK_OR_FAIL(resolve_calls == 1, "strict resolve-fail delete should attempt format target");
    CHECK_OR_FAIL(trammel_calls == 0, "strict resolve-fail delete should not touch trammel");
    CHECK_OR_FAIL(unmount_calls == 0, "strict resolve-fail delete should not unmount");
    CHECK_OR_FAIL(format_calls == 0, "strict resolve-fail delete should not format");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "strict resolve-fail delete should only call instance detail");
    CHECK_OR_FAIL(server.requests()[request_count_before].target == "/api/instance/detail",
                  "strict resolve-fail delete should fetch instance detail first");
    CHECK_OR_FAIL(output.find("删除实例失败：无法确认待格式化设备。原因: 实例磁盘路径为空") !=
                      std::string::npos,
                  "strict resolve-fail delete should keep strict failure message");
    CHECK_OR_FAIL(output.find("实例已删除，但本地清理未完成。") == std::string::npos,
                  "strict resolve-fail delete should not downgrade to warning");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after strict resolve-fail delete");
    CHECK_OR_FAIL(db.GetDomainInstance("inst-strict-resolve-fail") != nullptr,
                  "strict resolve-fail delete should keep local instance");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedCreateFixture("user-create-mounted", "token-create-mounted"),
                  "create mounted fixture should seed");

    instance_commands::internal::CreateDiskHooks hooks;
    hooks.resolve_create_disk_target = [&](const std::string&,
                                           instance_commands::internal::CreateDiskTarget&,
                                           std::string& error) {
      error = "设备已挂载，请先卸载。设备: /dev/sdb1，挂载点: /mnt/shared";
      return false;
    };
    ScopedCreateDiskHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.options["d"] = "domain-create";
    options.options["n"] = "CreateMounted";
    options.options["disk"] = "/dev/sdb1";
    int rc = 0;
    const std::string output = CaptureCreateOutput(options, &rc);

    CHECK_OR_FAIL(rc == 2, "create should reject mounted devices");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "create mounted-device failure should not call backend");
    CHECK_OR_FAIL(output.find("必须是未挂载的磁盘分区块设备路径") != std::string::npos,
                  "create mounted-device failure should explain unmounted requirement");
    CHECK_OR_FAIL(output.find("挂载点: /mnt/shared") != std::string::npos,
                  "create mounted-device failure should surface current mount point");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after create mounted-device failure");
    CHECK_OR_FAIL(db.GetDomainInstances().empty(),
                  "create mounted-device failure should not persist instance");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedCreateFixture("user-create-tmpfs", "token-create-tmpfs"),
                  "create tmpfs fixture should seed");

    instance_commands::internal::CreateDiskHooks hooks;
    hooks.resolve_create_disk_target = [&](const std::string&,
                                           instance_commands::internal::CreateDiskTarget&,
                                           std::string& error) {
      error = "设备路径不是块设备: /mnt/tmpfs";
      return false;
    };
    ScopedCreateDiskHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.options["d"] = "domain-create";
    options.options["n"] = "CreateTmpfs";
    options.options["disk"] = "/mnt/tmpfs";
    int rc = 0;
    const std::string output = CaptureCreateOutput(options, &rc);

    CHECK_OR_FAIL(rc == 2, "create should reject non-block-device paths");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "create non-block-device failure should not call backend");
    CHECK_OR_FAIL(output.find("设备路径不是块设备") != std::string::npos,
                  "create non-block-device failure should explain block-device requirement");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after create tmpfs failure");
    CHECK_OR_FAIL(db.GetDomainInstances().empty(),
                  "create non-block-device failure should not persist instance");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedCreateFixture("user-create-valid", "token-create-valid"),
                  "create valid fixture should seed");

    instance_commands::internal::CreateDiskHooks hooks;
    hooks.resolve_create_disk_target = [&](const std::string& disk,
                                           instance_commands::internal::CreateDiskTarget& target,
                                           std::string& error) {
      error.clear();
      target.device_path = disk;
      target.volume_id = "uuid-create-valid";
      target.volume_size_bytes = 1024;
      return true;
    };
    ScopedCreateDiskHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.options["d"] = "domain-create";
    options.options["n"] = "CreateValid";
    options.options["disk"] = "/dev/mock-create-valid";
    int rc = 0;
    const std::string output = CaptureCreateOutput(options, &rc);

    CHECK_OR_FAIL(rc == 0, "create should succeed for unmounted block device");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "create success should issue one backend request");
    const auto& request = server.requests().back();
    CHECK_OR_FAIL(request.target == "/api/instance/create",
                  "create success should call instance create API");
    CHECK_OR_FAIL(request.body.find("\"domainCode\":\"domain-create\"") != std::string::npos,
                  "create success should send domain code");
    CHECK_OR_FAIL(request.body.find("\"instanceName\":\"CreateValid\"") != std::string::npos,
                  "create success should send instance name");
    CHECK_OR_FAIL(
        request.body.find("\"volumnPath\":\"/dev/mock-create-valid\"") != std::string::npos,
        "create success should send device path");
    CHECK_OR_FAIL(output.find("安全域实例创建成功") != std::string::npos,
                  "create success should print success message");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after create success");
    auto created = db.GetDomainInstance("inst-create-valid");
    CHECK_OR_FAIL(created != nullptr, "create success should persist local instance");
    CHECK_OR_FAIL(created->disk_partition == "/dev/mock-create-valid",
                  "create success should persist device path");
  }

  {
    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.positional_args.push_back("inst-start-unsupported");
    options.options["domain-key"] = "BASE64_SKEY";
    int rc = 0;
    const std::string output = CaptureStartOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 2, "start should reject deprecated --domain-key");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "deprecated --domain-key should not call backend");
    CHECK_OR_FAIL(output.find("参数 --domain-key 已不再支持") != std::string::npos,
                  "start should explain that --domain-key is no longer supported");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedStartFixture("user-start-cancel", "token-start-cancel",
                         MakeStartDomain("domain-owner-start-cancel"),
                         MakeDeleteInstance("inst-start-cancel", "user-start-cancel",
                                            "/mnt/start-cancel", "启动测试 cancel", "已授权")),
        "start cancel fixture should seed");

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.positional_args.push_back("inst-start-cancel");
    int rc = 0;
    const std::string output = CaptureStartOutput(options, "n\n", &rc);

    CHECK_OR_FAIL(rc == 0, "start cancel should return 0");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "start cancel should not call backend after confirmation is declined");
    CHECK_OR_FAIL(output.find("操作已取消") != std::string::npos,
                  "start cancel should print cancellation message");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedStartFixture("user-start-success", "token-start-success",
                         MakeStartDomain("domain-owner-start-success"),
                         MakeDeleteInstance("inst-start-success", "user-start-success",
                                            "/mnt/start-success", "启动测试 success", "已授权")),
        "start success fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::StartHooks hooks;
    hooks.add_trammel_domain = [&](const std::string& path, int& domain_id, std::string& error) {
      error.clear();
      domain_id = 1101;
      calls.push_back("add:" + path);
      return true;
    };
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("remove:" + std::to_string(domain_id));
      return true;
    };
    hooks.mount_instance_device =
        [&](const std::string& disk_path, const std::string&, const std::string&,
            instance_commands::internal::InstanceMountState& state, std::string& error) {
          error.clear();
          state = {};
          state.mount_point = disk_path;
          calls.push_back("mount:" + disk_path);
          return true;
        };
    ScopedStartHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-start-success");
    int rc = 0;
    const std::string output = CaptureStartOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 0, "start success should return 0");
    CHECK_OR_FAIL(calls.size() == 2 && calls[0] == "mount:/mnt/start-success" &&
                      calls[1] == "add:/mnt/start-success",
                  "start success should mount disk, add trammel domain and not roll back");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 2,
                  "start success should call instance detail and run");
    const auto& requests = server.requests();
    CHECK_OR_FAIL(requests[request_count_before].target == "/api/instance/detail" &&
                      requests[request_count_before].body.find(
                          "\"instanceCode\":\"inst-start-success\"") != std::string::npos,
                  "start success should fetch instance detail first");
    CHECK_OR_FAIL(requests[request_count_before + 1].target == "/api/instance/run" &&
                      requests[request_count_before + 1].body.find(
                          "\"instanceCode\":\"inst-start-success\"") != std::string::npos,
                  "start success should then call instance run");
    CHECK_OR_FAIL(output.find("安全域实例 \"启动测试 success\" 已启动") != std::string::npos,
                  "start success should print success message");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after start success");
    auto started = db.GetDomainInstance("inst-start-success");
    CHECK_OR_FAIL(started != nullptr, "start success should persist local instance");
    CHECK_OR_FAIL(started->status == "运行中", "start success should persist running status");
    CHECK_OR_FAIL(started->extra.find(start_success_key) != std::string::npos,
                  "start success should persist forwarded key ciphertext");
    CHECK_OR_FAIL(started->extra.find("\"trammel_domain_id\":\"1101\"") != std::string::npos,
                  "start success should persist trammel domain id");
  }

  {
    // Security contract: without a mount hook the real mount path runs, and a disk path that is
    // not a block device (i.e. a plain unencrypted filesystem path) must abort the start.
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedStartFixture("user-start-success", "token-start-success",
                         MakeStartDomain("domain-owner-start-success"),
                         MakeDeleteInstance("inst-start-success", "user-start-success",
                                            "/mnt/start-plain-path", "启动测试 success", "已授权")),
        "start plain-path fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::StartHooks hooks;
    hooks.add_trammel_domain = [&](const std::string& path, int& domain_id, std::string& error) {
      error.clear();
      domain_id = 1102;
      calls.push_back("add:" + path);
      return true;
    };
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("remove:" + std::to_string(domain_id));
      return true;
    };
    ScopedStartHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-start-success");
    int rc = 0;
    const std::string output = CaptureStartOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 1, "start with non-block-device disk path should fail");
    CHECK_OR_FAIL(calls.empty(),
                  "start with non-block-device disk path should not touch trammel hooks");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "start with non-block-device disk path should only call instance detail");
    CHECK_OR_FAIL(output.find("实例磁盘路径不是块设备") != std::string::npos,
                  "start with non-block-device disk path should explain the LUKS requirement");
    CHECK_OR_FAIL(output.find("解锁并挂载实例加密盘失败") != std::string::npos,
                  "start with non-block-device disk path should report mount failure");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after plain-path failure");
    auto instance = db.GetDomainInstance("inst-start-success");
    CHECK_OR_FAIL(instance != nullptr && instance->status == "已授权",
                  "start with non-block-device disk path should keep instance status unchanged");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedStartFixture("user-start-detail-fail", "token-start-detail-fail",
                                   MakeStartDomain("domain-owner-start-detail-fail"),
                                   MakeDeleteInstance(
                                       "inst-start-detail-fail", "user-start-detail-fail",
                                       "/mnt/start-detail-fail", "启动测试 detail fail", "已授权")),
                  "start detail failure fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::StartHooks hooks;
    hooks.add_trammel_domain = [&](const std::string& path, int& domain_id, std::string& error) {
      error.clear();
      domain_id = 0;
      calls.push_back("add:" + path);
      return true;
    };
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("remove:" + std::to_string(domain_id));
      return true;
    };
    ScopedStartHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-start-detail-fail");
    int rc = 0;
    const std::string output = CaptureStartOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 1, "start detail failure should return 1");
    CHECK_OR_FAIL(calls.empty(), "start detail failure should not touch trammel hooks");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "start detail failure should only call instance detail");
    CHECK_OR_FAIL(server.requests()[request_count_before].target == "/api/instance/detail" &&
                      server.requests()[request_count_before].body.find(
                          "\"instanceCode\":\"inst-start-detail-fail\"") != std::string::npos,
                  "start detail failure should request instance detail");
    CHECK_OR_FAIL(output.find("调用后端接口失败: 获取实例详情") != std::string::npos,
                  "start detail failure should explain detail API failure");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after detail failure");
    auto instance = db.GetDomainInstance("inst-start-detail-fail");
    CHECK_OR_FAIL(instance != nullptr && instance->status == "已授权",
                  "start detail failure should keep local instance unchanged");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedStartFixture("user-start-missing-key", "token-start-missing-key",
                                   MakeStartDomain("domain-owner-start-missing-key"),
                                   MakeDeleteInstance(
                                       "inst-start-missing-key", "user-start-missing-key",
                                       "/mnt/start-missing-key", "启动测试 missing key", "已授权")),
                  "start missing key fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::StartHooks hooks;
    hooks.add_trammel_domain = [&](const std::string& path, int& domain_id, std::string& error) {
      error.clear();
      domain_id = 0;
      calls.push_back("add:" + path);
      return true;
    };
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("remove:" + std::to_string(domain_id));
      return true;
    };
    ScopedStartHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-start-missing-key");
    int rc = 0;
    const std::string output = CaptureStartOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 1, "start missing key should return 1");
    CHECK_OR_FAIL(calls.empty(), "start missing key should not touch trammel hooks");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "start missing key should only call instance detail");
    CHECK_OR_FAIL(server.requests()[request_count_before].target == "/api/instance/detail" &&
                      server.requests()[request_count_before].body.find(
                          "\"instanceCode\":\"inst-start-missing-key\"") != std::string::npos,
                  "start missing key should request instance detail");
    CHECK_OR_FAIL(output.find("缺少 encryptedDomainPriKey") != std::string::npos,
                  "start missing key should explain missing forwarded key");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after missing key failure");
    auto instance = db.GetDomainInstance("inst-start-missing-key");
    CHECK_OR_FAIL(instance != nullptr && instance->status == "已授权",
                  "start missing key should keep local instance unchanged");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(
        SeedStartFixture(
            "user-start-creator-empty", "token-start-creator-empty", MakeStartDomain(""),
            MakeDeleteInstance("inst-start-creator-empty", "user-start-creator-empty",
                               "/mnt/start-creator-empty", "启动测试 creator empty", "已授权")),
        "start creator-empty fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::StartHooks hooks;
    hooks.add_trammel_domain = [&](const std::string& path, int& domain_id, std::string& error) {
      error.clear();
      domain_id = 1201;
      calls.push_back("add:" + path);
      return true;
    };
    hooks.remove_trammel_domain = [&](int domain_id, std::string& error) {
      error.clear();
      calls.push_back("remove:" + std::to_string(domain_id));
      return true;
    };
    hooks.mount_instance_device =
        [&](const std::string& disk_path, const std::string&, const std::string&,
            instance_commands::internal::InstanceMountState& state, std::string& error) {
          error.clear();
          state = {};
          state.mount_point = disk_path;
          calls.push_back("mount:" + disk_path);
          return true;
        };
    ScopedStartHooks scoped_hooks(hooks);

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.force = true;
    options.positional_args.push_back("inst-start-creator-empty");
    int rc = 0;
    const std::string output = CaptureStartOutput(options, "", &rc);

    CHECK_OR_FAIL(rc == 0, "start creator-empty success should return 0");
    CHECK_OR_FAIL(calls.size() == 2 && calls[0] == "mount:/mnt/start-creator-empty" &&
                      calls[1] == "add:/mnt/start-creator-empty",
                  "start creator-empty success should mount disk and add trammel domain");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 3,
                  "start creator-empty success should call detail, domain detail and run");
    const auto& requests = server.requests();
    CHECK_OR_FAIL(requests[request_count_before].target == "/api/instance/detail" &&
                      requests[request_count_before].body.find(
                          "\"instanceCode\":\"inst-start-creator-empty\"") != std::string::npos,
                  "start creator-empty success should request instance detail first");
    CHECK_OR_FAIL(requests[request_count_before + 1].target == "/api/domain/detail" &&
                      requests[request_count_before + 1].body.find(
                          "\"domainCode\":\"domain-smoke\"") != std::string::npos,
                  "start creator-empty success should hydrate domain creator");
    CHECK_OR_FAIL(requests[request_count_before + 2].target == "/api/instance/run" &&
                      requests[request_count_before + 2].body.find(
                          "\"instanceCode\":\"inst-start-creator-empty\"") != std::string::npos,
                  "start creator-empty success should call instance run");
    CHECK_OR_FAIL(output.find("安全域实例 \"启动测试 creator empty\" 已启动") != std::string::npos,
                  "start creator-empty success should print success message");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after creator-empty success");
    auto started = db.GetDomainInstance("inst-start-creator-empty");
    CHECK_OR_FAIL(started != nullptr && started->status == "运行中",
                  "start creator-empty success should persist running status");
    CHECK_OR_FAIL(started->extra.find(start_creator_missing_key) != std::string::npos,
                  "start creator-empty success should persist forwarded key ciphertext");
    auto domain = db.GetDomain("domain-smoke");
    CHECK_OR_FAIL(domain != nullptr && domain->creator == "domain-owner-start-creator-empty",
                  "start creator-empty success should refresh and persist domain creator");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    const std::filesystem::path instance_root =
        std::filesystem::path(fixture.home) / "export-success";
    const std::filesystem::path report_file = instance_root / "docs" / "report.txt";
    const std::filesystem::path result_file = instance_root / "docs" / "result.csv";
    CHECK_OR_FAIL(WriteTextFile(report_file, "export-report"),
                  "export success fixture should create report file");
    CHECK_OR_FAIL(WriteTextFile(result_file, "export-result"),
                  "export success fixture should create result file");
    CHECK_OR_FAIL(
        SeedExportFixture("user-export-success", "token-export-success",
                          MakeDeleteInstance("inst-export-success", "user-export-success",
                                             instance_root.string(), "导出测试 success", "运行中")),
        "export success fixture should seed");

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.positional_args.push_back("inst-export-success");
    options.options["files"] = report_file.string() + "," + result_file.string();
    options.options["reason"] = "项目汇报";
    int rc = 0;
    const std::string output = CaptureExportOutput(options, &rc);

    CHECK_OR_FAIL(rc == 0, "export success should return 0");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "export success should issue one backend request");
    const auto& request = server.requests().back();
    CHECK_OR_FAIL(request.target == "/api/instanceApply/create",
                  "export success should call instance apply create API");
    CHECK_OR_FAIL(request.body.find("\"applyType\":2") != std::string::npos,
                  "export success should send export apply type");
    CHECK_OR_FAIL(
        request.body.find("\"instanceCode\":\"inst-export-success\"") != std::string::npos,
        "export success should send instance code");
    CHECK_OR_FAIL(
        request.body.find("\"filePath\":\"" + report_file.string() + "\"") != std::string::npos,
        "export success should send first file path");
    CHECK_OR_FAIL(
        request.body.find("\"filePath\":\"" + result_file.string() + "\"") != std::string::npos,
        "export success should send second file path");
    CHECK_OR_FAIL(output.find("文件导出申请已提交") != std::string::npos,
                  "export success should print success message");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after export success");
    auto audit = db.GetAuditByApplyCode("apply-export-create");
    CHECK_OR_FAIL(audit != nullptr, "export success should persist audit");
    CHECK_OR_FAIL(audit->instance_code == "inst-export-success",
                  "export success should persist instance code");
    CHECK_OR_FAIL(audit->file_count == 2, "export success should persist file count");
    CHECK_OR_FAIL(audit->reason == "项目汇报", "export success should persist export reason");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    const std::filesystem::path instance_root =
        std::filesystem::path(fixture.home) / "export-outside";
    const std::filesystem::path valid_file = instance_root / "inside" / "a.txt";
    const std::filesystem::path outside_file_b =
        std::filesystem::path(fixture.home) / "outside" / "b.txt";
    const std::filesystem::path outside_file_c =
        std::filesystem::path(fixture.home) / "outside" / "c.txt";
    CHECK_OR_FAIL(WriteTextFile(valid_file, "inside"),
                  "export outside fixture should create valid file");
    CHECK_OR_FAIL(WriteTextFile(outside_file_b, "outside-b"),
                  "export outside fixture should create outside file b");
    CHECK_OR_FAIL(WriteTextFile(outside_file_c, "outside-c"),
                  "export outside fixture should create outside file c");
    CHECK_OR_FAIL(
        SeedExportFixture("user-export-outside", "token-export-outside",
                          MakeDeleteInstance("inst-export-outside", "user-export-outside",
                                             instance_root.string(), "导出测试 outside", "运行中")),
        "export outside fixture should seed");

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.positional_args.push_back("inst-export-outside");
    options.options["files"] =
        valid_file.string() + "," + outside_file_b.string() + "," + outside_file_c.string();
    int rc = 0;
    const std::string output = CaptureExportOutput(options, &rc);

    CHECK_OR_FAIL(rc == 2, "export should reject files outside instance path");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "export outside-path failure should not call backend");
    CHECK_OR_FAIL(output.find("以下文件不在安全域实例") != std::string::npos,
                  "export outside-path failure should explain instance-path restriction");
    CHECK_OR_FAIL(output.find(outside_file_b.string()) != std::string::npos,
                  "export outside-path failure should list outside file b");
    CHECK_OR_FAIL(output.find(outside_file_c.string()) != std::string::npos,
                  "export outside-path failure should list outside file c");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after export outside-path failure");
    CHECK_OR_FAIL(db.GetAudits("inst-export-outside", 2).empty(),
                  "export outside-path failure should not persist audit");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    const std::filesystem::path instance_root =
        std::filesystem::path(fixture.home) / "export-symlink";
    const std::filesystem::path outside_file =
        std::filesystem::path(fixture.home) / "outside-real" / "escape.txt";
    const std::filesystem::path symlink_file = instance_root / "inside" / "escape-link.txt";
    CHECK_OR_FAIL(WriteTextFile(outside_file, "escaped"),
                  "export symlink fixture should create outside target");
    std::error_code create_dir_error;
    std::filesystem::create_directories(symlink_file.parent_path(), create_dir_error);
    CHECK_OR_FAIL(!create_dir_error, "export symlink fixture should create instance directory");
    std::error_code symlink_error;
    std::filesystem::create_symlink(outside_file, symlink_file, symlink_error);
    CHECK_OR_FAIL(!symlink_error, "export symlink fixture should create symlink");
    CHECK_OR_FAIL(
        SeedExportFixture("user-export-symlink", "token-export-symlink",
                          MakeDeleteInstance("inst-export-symlink", "user-export-symlink",
                                             instance_root.string(), "导出测试 symlink", "运行中")),
        "export symlink fixture should seed");

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.positional_args.push_back("inst-export-symlink");
    options.options["files"] = symlink_file.string();
    int rc = 0;
    const std::string output = CaptureExportOutput(options, &rc);

    CHECK_OR_FAIL(rc == 2, "export should reject symlink escapes");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "export symlink escape should not call backend");
    CHECK_OR_FAIL(output.find(symlink_file.string()) != std::string::npos,
                  "export symlink escape should list symlink input path");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after export symlink failure");
    CHECK_OR_FAIL(db.GetAudits("inst-export-symlink", 2).empty(),
                  "export symlink escape should not persist audit");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    const std::filesystem::path instance_root =
        std::filesystem::path(fixture.home) / "export-missing";
    const std::filesystem::path missing_file = instance_root / "inside" / "missing.txt";
    std::error_code create_dir_error;
    std::filesystem::create_directories(missing_file.parent_path(), create_dir_error);
    CHECK_OR_FAIL(!create_dir_error, "export missing fixture should create instance directory");
    CHECK_OR_FAIL(
        SeedExportFixture("user-export-missing", "token-export-missing",
                          MakeDeleteInstance("inst-export-missing", "user-export-missing",
                                             instance_root.string(), "导出测试 missing", "运行中")),
        "export missing fixture should seed");

    const size_t request_count_before = server.requests().size();
    CommandOptions options;
    options.positional_args.push_back("inst-export-missing");
    options.options["files"] = missing_file.string();
    int rc = 0;
    const std::string output = CaptureExportOutput(options, &rc);

    CHECK_OR_FAIL(rc == 9, "export missing file should preserve existing not-found error");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "export missing file should not call backend");
    CHECK_OR_FAIL(output.find("文件不存在: " + missing_file.string()) != std::string::npos,
                  "export missing file should report missing path");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after export missing-file failure");
    CHECK_OR_FAIL(db.GetAudits("inst-export-missing", 2).empty(),
                  "export missing file should not persist audit");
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
    CHECK_OR_FAIL(requests.size() == 35,
                  "cli contract smoke should issue expected remote requests");
    CHECK_OR_FAIL(requests[0].target == "/api/instance/detail" &&
                      requests[0].body.find("\"instanceCode\":\"inst-force\"") != std::string::npos,
                  "force-cancel delete should refresh instance status first");
    CHECK_OR_FAIL(
        requests[1].target == "/api/instance/detail" &&
            requests[1].body.find("\"instanceCode\":\"inst-success\"") != std::string::npos,
        "running delete should fetch backend detail first");
    CHECK_OR_FAIL(
        requests[2].target == "/api/instance/delete" &&
            requests[2].body.find("\"instanceCode\":\"inst-success\"") != std::string::npos,
        "running delete should hit instance delete API");
    CHECK_OR_FAIL(requests[3].target == "/api/instance/detail" &&
                      requests[3].body.find("\"instanceCode\":\"inst-nonrunning-force\"") !=
                          std::string::npos,
                  "non-running force delete should fetch backend detail first");
    CHECK_OR_FAIL(requests[4].target == "/api/instance/delete" &&
                      requests[4].body.find("\"instanceCode\":\"inst-nonrunning-force\"") !=
                          std::string::npos,
                  "non-running force delete should hit instance delete API");
    CHECK_OR_FAIL(requests[5].target == "/api/instance/detail" &&
                      requests[5].body.find("\"instanceCode\":\"inst-nonrunning-confirm\"") !=
                          std::string::npos,
                  "non-running confirmed delete should fetch backend detail first");
    CHECK_OR_FAIL(requests[6].target == "/api/instance/delete" &&
                      requests[6].body.find("\"instanceCode\":\"inst-nonrunning-confirm\"") !=
                          std::string::npos,
                  "non-running confirmed delete should hit instance delete API");
    CHECK_OR_FAIL(
        requests[7].target == "/api/instance/detail" &&
            requests[7].body.find("\"instanceCode\":\"inst-remote-running\"") != std::string::npos,
        "remote-running delete should fetch backend detail first");
    CHECK_OR_FAIL(
        requests[8].target == "/api/instance/delete" &&
            requests[8].body.find("\"instanceCode\":\"inst-remote-running\"") != std::string::npos,
        "remote-running delete should hit instance delete API");
    CHECK_OR_FAIL(
        requests[9].target == "/api/instance/detail" &&
            requests[9].body.find("\"instanceCode\":\"inst-detail-fallback\"") != std::string::npos,
        "detail-fallback delete should still attempt backend detail");
    CHECK_OR_FAIL(requests[10].target == "/api/instance/delete" &&
                      requests[10].body.find("\"instanceCode\":\"inst-detail-fallback\"") !=
                          std::string::npos,
                  "detail-fallback delete should still hit instance delete API");
    CHECK_OR_FAIL(requests[11].target == "/api/instance/detail" &&
                      requests[11].body.find("\"instanceCode\":\"inst-force-resolve-fail\"") !=
                          std::string::npos,
                  "force resolve-fail delete should fetch instance detail first");
    CHECK_OR_FAIL(requests[12].target == "/api/instance/delete" &&
                      requests[12].body.find("\"instanceCode\":\"inst-force-resolve-fail\"") !=
                          std::string::npos,
                  "force resolve-fail delete should still hit instance delete API");
    CHECK_OR_FAIL(requests[13].target == "/api/instance/detail" &&
                      requests[13].body.find("\"instanceCode\":\"inst-force-trammel-fail\"") !=
                          std::string::npos,
                  "force trammel-fail delete should fetch instance detail first");
    CHECK_OR_FAIL(requests[14].target == "/api/instance/delete" &&
                      requests[14].body.find("\"instanceCode\":\"inst-force-trammel-fail\"") !=
                          std::string::npos,
                  "force trammel-fail delete should still hit instance delete API");
    CHECK_OR_FAIL(requests[15].target == "/api/instance/detail" &&
                      requests[15].body.find("\"instanceCode\":\"inst-force-unmount-fail\"") !=
                          std::string::npos,
                  "force unmount-fail delete should fetch instance detail first");
    CHECK_OR_FAIL(requests[16].target == "/api/instance/delete" &&
                      requests[16].body.find("\"instanceCode\":\"inst-force-unmount-fail\"") !=
                          std::string::npos,
                  "force unmount-fail delete should still hit instance delete API");
    CHECK_OR_FAIL(requests[17].target == "/api/instance/detail" &&
                      requests[17].body.find("\"instanceCode\":\"inst-force-format-fail\"") !=
                          std::string::npos,
                  "force format-fail delete should fetch instance detail first");
    CHECK_OR_FAIL(requests[18].target == "/api/instance/delete" &&
                      requests[18].body.find("\"instanceCode\":\"inst-force-format-fail\"") !=
                          std::string::npos,
                  "force format-fail delete should still hit instance delete API");
    CHECK_OR_FAIL(requests[19].target == "/api/instance/detail" &&
                      requests[19].body.find("\"instanceCode\":\"inst-strict-resolve-fail\"") !=
                          std::string::npos,
                  "strict resolve-fail delete should still fetch instance detail first");
    CHECK_OR_FAIL(
        requests[20].target == "/api/instance/create" &&
            requests[20].body.find("\"instanceName\":\"CreateValid\"") != std::string::npos,
        "valid create should hit instance create API before audit list");
    CHECK_OR_FAIL(
        requests[21].target == "/api/instance/detail" &&
            requests[21].body.find("\"instanceCode\":\"inst-start-success\"") != std::string::npos,
        "start success should fetch instance detail");
    CHECK_OR_FAIL(
        requests[22].target == "/api/instance/run" &&
            requests[22].body.find("\"instanceCode\":\"inst-start-success\"") != std::string::npos,
        "start success should call instance run");
    CHECK_OR_FAIL(
        requests[23].target == "/api/instance/detail" &&
            requests[23].body.find("\"instanceCode\":\"inst-start-success\"") != std::string::npos,
        "start with non-block-device disk path should fetch instance detail");
    CHECK_OR_FAIL(requests[24].target == "/api/instance/detail" &&
                      requests[24].body.find("\"instanceCode\":\"inst-start-detail-fail\"") !=
                          std::string::npos,
                  "start detail failure should still attempt instance detail");
    CHECK_OR_FAIL(requests[25].target == "/api/instance/detail" &&
                      requests[25].body.find("\"instanceCode\":\"inst-start-missing-key\"") !=
                          std::string::npos,
                  "start missing key should still attempt instance detail");
    CHECK_OR_FAIL(requests[26].target == "/api/instance/detail" &&
                      requests[26].body.find("\"instanceCode\":\"inst-start-creator-empty\"") !=
                          std::string::npos,
                  "start creator-empty success should fetch instance detail");
    CHECK_OR_FAIL(
        requests[27].target == "/api/domain/detail" &&
            requests[27].body.find("\"domainCode\":\"domain-smoke\"") != std::string::npos,
        "start creator-empty success should fetch domain detail");
    CHECK_OR_FAIL(requests[28].target == "/api/instance/run" &&
                      requests[28].body.find("\"instanceCode\":\"inst-start-creator-empty\"") !=
                          std::string::npos,
                  "start creator-empty success should call instance run");
    CHECK_OR_FAIL(
        requests[29].target == "/api/instanceApply/create" &&
            requests[29].body.find("\"applyType\":2") != std::string::npos &&
            requests[29].body.find("\"instanceCode\":\"inst-export-success\"") != std::string::npos,
        "export success should call instance apply create before audit list");
    CHECK_OR_FAIL(requests[30].target == "/api/domain/list",
                  "audit list should preload creator domains first");
    CHECK_OR_FAIL(
        requests[31].target == "/api/instance/list" &&
            requests[31].body.find("\"domainCode\":\"domain-audit\"") != std::string::npos,
        "audit list should preload instances for each creator domain");
    CHECK_OR_FAIL(requests[32].target == "/api/instance/listAudit",
                  "audit list should fetch pending instance audits");
    CHECK_OR_FAIL(requests[33].target == "/api/instanceApply/listAudit" &&
                      requests[33].body.find("\"applyType\":1") != std::string::npos,
                  "audit list should fetch whitelist audits");
    CHECK_OR_FAIL(requests[34].target == "/api/instanceApply/listAudit" &&
                      requests[34].body.find("\"applyType\":2") != std::string::npos,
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

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    CHECK_OR_FAIL(SeedAuditListFixture("user-submit-removed", "token-submit-removed"),
                  "submit removed fixture should seed");

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureParserOutput(
        {"dv", "instance", "submit", "inst-any", "--apply-code", "apply-any"}, &rc);

    CHECK_OR_FAIL(rc == 2, "removed submit action should be unknown");
    CHECK_OR_FAIL(output.find("未知操作: submit") != std::string::npos,
                  "removed submit action should report unknown action");
    CHECK_OR_FAIL(server.requests().size() == request_count_before,
                  "removed submit action should not call backend");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    Domain domain = MakeStartDomain("user-show-whitelist");
    domain.public_key = show_key_pair.public_key;
    DomainInstance instance =
        MakeDeleteInstance("inst-show-whitelist", "user-show-whitelist", "/mnt/show-whitelist",
                           "展示测试 whitelist", "运行中", "{\"trammel_domain_id\":\"2101\"}");
    FileItem whitelist_item;
    whitelist_item.file_code = "white-file-1";
    whitelist_item.file_name = "white-app";
    whitelist_item.file_path = "/opt/app/white-app";
    whitelist_item.file_hash = whitelist_hash;
    whitelist_item.file_size = 4096;
    Audit audit = MakeAudit("apply-white-auto", 1, instance.instance_code, instance.domain_code,
                            "user-show-whitelist", "已授权", {whitelist_item},
                            "2026-04-02T10:00:00.000+08:00");
    CHECK_OR_FAIL(
        SeedShowFixture("user-show-whitelist", "token-show-whitelist", domain, instance, {audit}),
        "whitelist show fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_proc_whitelist = [&](int domain_id, const std::string& path,
                                   const std::string& hash_hex, std::string& error) {
      error.clear();
      calls.push_back("proc:" + std::to_string(domain_id) + ":" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-show-whitelist");
    options.options["section"] = "whitelist";

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string first_output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "whitelist show should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 4,
                  "whitelist show should use detail/list/files/files");
    CHECK_OR_FAIL(calls.size() == 1, "whitelist show should auto-submit authorized whitelist once");
    CHECK_OR_FAIL(first_output.find("【验证成功的授权列表】") != std::string::npos,
                  "whitelist show should print success summary section");
    CHECK_OR_FAIL(first_output.find("apply-white-auto") != std::string::npos,
                  "whitelist show should include apply code in success summary");
    CHECK_OR_FAIL(
        first_output.find("【验证成功的授权项可继续后续业务流程。】") != std::string::npos,
        "whitelist show should print success follow-up hint");
    CHECK_OR_FAIL(first_output.find("暂无验证失败的授权项。") != std::string::npos,
                  "whitelist show should print empty failure summary");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after whitelist auto-submit");
    auto persisted_audit = db.GetAuditByApplyCode("apply-white-auto");
    CHECK_OR_FAIL(persisted_audit != nullptr, "whitelist audit should persist");
    CHECK_OR_FAIL(!persisted_audit->file_items.empty() &&
                      persisted_audit->file_items.front().kernel_submitted,
                  "whitelist auto-submit should persist kernel_submitted");

    const std::string second_output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "whitelist show repeat should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 8,
                  "whitelist show repeat should still refresh remote state");
    CHECK_OR_FAIL(calls.size() == 1, "whitelist show repeat should not resubmit kernel whitelist");
    CHECK_OR_FAIL(second_output.find("【验证成功的授权列表】") == std::string::npos,
                  "whitelist show repeat should not print duplicate success summary");
    CHECK_OR_FAIL(second_output.find("【验证失败的授权列表】") == std::string::npos,
                  "whitelist show repeat should not print summary when no attempts happen");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    Domain domain = MakeStartDomain("user-show-export-mixed");
    domain.public_key = show_key_pair.public_key;
    DomainInstance instance =
        MakeDeleteInstance("inst-show-export-mixed", "user-show-export-mixed",
                           "/mnt/show-export-mixed", "展示测试 export mixed", "运行中");
    FileItem file1;
    file1.file_code = "export-file-1";
    file1.file_name = "export-1.txt";
    file1.file_path = "/exports/export-1.txt";
    file1.file_hash = export_hash_1;
    file1.file_size = 100;
    FileItem file2;
    file2.file_code = "export-file-2";
    file2.file_name = "export-2.txt";
    file2.file_path = "/exports/export-2.txt";
    file2.file_hash = export_hash_2;
    file2.file_size = 200;
    FileItem file3;
    file3.file_code = "export-file-3";
    file3.file_name = "export-3.txt";
    file3.file_path = "/exports/export-3.txt";
    file3.file_hash = export_hash_3;
    file3.file_size = 300;
    FileItem file4;
    file4.file_code = "export-file-4";
    file4.file_name = "export-4.txt";
    file4.file_path = "/exports/export-4.txt";
    file4.file_hash = export_hash_4;
    file4.file_size = 400;
    Audit audit = MakeAudit("apply-export-auto", 2, instance.instance_code, instance.domain_code,
                            "user-show-export-mixed", "待审核", {file1, file2, file3, file4},
                            "2026-04-02T11:00:00.000+08:00");
    CHECK_OR_FAIL(SeedShowFixture("user-show-export-mixed", "token-show-export-mixed", domain,
                                  instance, {audit}),
                  "export mixed show fixture should seed");

    std::vector<std::string> calls;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string& path, const std::string& hash_hex,
                                   std::string& error) {
      error.clear();
      calls.push_back("file:" + path + ":" + hash_hex);
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-show-export-mixed");
    options.options["section"] = "exports";

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string first_output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "export mixed show should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 4,
                  "export mixed show should use detail/list/files/files");
    CHECK_OR_FAIL(calls.size() == 2,
                  "export mixed show should submit each authorized file exactly once");
    CHECK_OR_FAIL(first_output.find("【验证成功的授权列表】") != std::string::npos,
                  "export mixed show should print success summary section");
    CHECK_OR_FAIL(first_output.find("apply-export-auto") != std::string::npos &&
                      first_output.find("export-file-1") != std::string::npos &&
                      first_output.find("export-file-2") != std::string::npos,
                  "export mixed show should include authorized export files in success summary");
    CHECK_OR_FAIL(first_output.find("暂无验证失败的授权项。") != std::string::npos,
                  "export mixed show should print empty failure summary");
    CHECK_OR_FAIL(
        first_output.find("【验证成功的授权项可继续后续业务流程。】") != std::string::npos,
        "export mixed show should print success follow-up hint");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after export mixed auto-submit");
    auto persisted_audit = db.GetAuditByApplyCode("apply-export-auto");
    CHECK_OR_FAIL(persisted_audit != nullptr && persisted_audit->file_items.size() == 4,
                  "export mixed audit should persist");
    CHECK_OR_FAIL(persisted_audit->file_items[0].kernel_submitted &&
                      persisted_audit->file_items[1].kernel_submitted,
                  "authorized export files should persist kernel_submitted");
    CHECK_OR_FAIL(!persisted_audit->file_items[2].kernel_submitted &&
                      !persisted_audit->file_items[3].kernel_submitted,
                  "pending and rejected export files should remain unsubmitted");

    const std::string second_output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "export mixed show repeat should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 8,
                  "export mixed show repeat should still refresh remote state");
    CHECK_OR_FAIL(calls.size() == 2,
                  "export mixed show repeat should not resubmit already submitted files");
    CHECK_OR_FAIL(second_output.find("【验证成功的授权列表】") == std::string::npos,
                  "export mixed show repeat should not print duplicate success summary");
    CHECK_OR_FAIL(second_output.find("【验证失败的授权列表】") == std::string::npos,
                  "export mixed show repeat should not print summary when no attempts happen");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    Domain domain = MakeStartDomain("user-show-export-partial");
    domain.public_key = show_key_pair.public_key;
    DomainInstance instance =
        MakeDeleteInstance("inst-show-export-partial", "user-show-export-partial",
                           "/mnt/show-export-partial", "展示测试 export partial", "运行中");
    FileItem file1;
    file1.file_code = "partial-file-1";
    file1.file_name = "partial-1.txt";
    file1.file_path = "/exports/partial-1.txt";
    file1.file_hash = partial_hash_1;
    file1.file_size = 111;
    FileItem file2;
    file2.file_code = "partial-file-2";
    file2.file_name = "partial-2.txt";
    file2.file_path = "/exports/partial-2.txt";
    file2.file_hash = partial_hash_2;
    file2.file_size = 222;
    Audit audit = MakeAudit("apply-export-partial", 2, instance.instance_code, instance.domain_code,
                            "user-show-export-partial", "已授权", {file1, file2},
                            "2026-04-02T12:00:00.000+08:00");
    CHECK_OR_FAIL(SeedShowFixture("user-show-export-partial", "token-show-export-partial", domain,
                                  instance, {audit}),
                  "export partial show fixture should seed");

    std::vector<std::string> calls;
    int partial_failures = 0;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string& path, const std::string& hash_hex,
                                   std::string& error) {
      calls.push_back("file:" + path + ":" + hash_hex);
      if (path == "/exports/partial-2.txt" && partial_failures == 0) {
        ++partial_failures;
        error = "mock add whitelist failure";
        return false;
      }
      error.clear();
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-show-export-partial");
    options.options["section"] = "exports";

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string first_output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "export partial show should succeed despite partial failure");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 4,
                  "export partial show should use detail/list/files/files");
    CHECK_OR_FAIL(calls.size() == 2, "export partial show should attempt both authorized files");
    CHECK_OR_FAIL(first_output.find("【验证成功的授权列表】") != std::string::npos &&
                      first_output.find("partial-file-1") != std::string::npos,
                  "export partial show should summarize successful file submit");
    CHECK_OR_FAIL(first_output.find("【验证失败的授权列表】") != std::string::npos &&
                      first_output.find("partial-file-2") != std::string::npos &&
                      first_output.find("mock add whitelist failure") != std::string::npos,
                  "export partial show should summarize failed file submit");
    CHECK_OR_FAIL(
        first_output.find("【验证成功的授权项可继续后续业务流程。】") != std::string::npos,
        "export partial show should print success follow-up hint");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after export partial show");
    auto persisted_audit = db.GetAuditByApplyCode("apply-export-partial");
    CHECK_OR_FAIL(persisted_audit != nullptr && persisted_audit->file_items.size() == 2,
                  "export partial audit should persist");
    CHECK_OR_FAIL(persisted_audit->file_items[0].kernel_submitted,
                  "successful export file should persist kernel_submitted");
    CHECK_OR_FAIL(!persisted_audit->file_items[1].kernel_submitted,
                  "failed export file should remain retryable");

    const std::string second_output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "export partial show retry should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 8,
                  "export partial show retry should still refresh remote state");
    CHECK_OR_FAIL(calls.size() == 3, "export partial show retry should only retry the failed file");
    CHECK_OR_FAIL(second_output.find("【验证成功的授权列表】") != std::string::npos &&
                      second_output.find("partial-file-2") != std::string::npos,
                  "export partial show retry should summarize retried success");
    CHECK_OR_FAIL(second_output.find("暂无验证失败的授权项。") != std::string::npos,
                  "export partial show retry should print empty failure summary");

    persisted_audit = db.GetAuditByApplyCode("apply-export-partial");
    CHECK_OR_FAIL(persisted_audit != nullptr && persisted_audit->file_items[1].kernel_submitted,
                  "export partial retry should persist kernel_submitted after success");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    Domain domain = MakeStartDomain("user-show-info");
    domain.public_key = show_key_pair.public_key;
    DomainInstance instance = MakeDeleteInstance("inst-show-info", "user-show-info",
                                                 "/mnt/show-info", "展示测试 info", "运行中");
    FileItem item;
    item.file_code = "info-white-file";
    item.file_name = "info-white-app";
    item.file_path = "/opt/info-white-app";
    item.file_hash = whitelist_hash;
    item.file_size = 512;
    Audit audit = MakeAudit("apply-info-white", 1, instance.instance_code, instance.domain_code,
                            "user-show-info", "已授权", {item}, "2026-04-02T12:30:00.000+08:00");
    CHECK_OR_FAIL(SeedShowFixture("user-show-info", "token-show-info", domain, instance, {audit}),
                  "show info fixture should seed");

    int file_calls = 0;
    int proc_calls = 0;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string&, const std::string&, std::string& error) {
      ++file_calls;
      error.clear();
      return true;
    };
    hooks.add_proc_whitelist = [&](int, const std::string&, const std::string&,
                                   std::string& error) {
      ++proc_calls;
      error.clear();
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-show-info");
    options.options["section"] = "info";
    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureShowOutput(options, &rc);

    CHECK_OR_FAIL(rc == 0, "show info should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "show info should only call instance detail");
    CHECK_OR_FAIL(file_calls == 0 && proc_calls == 0,
                  "show info should not trigger auto-submit hooks");
    CHECK_OR_FAIL(output.find("基本信息") != std::string::npos,
                  "show info should still render basic information");
    CHECK_OR_FAIL(output.find("【验证成功的授权列表】") == std::string::npos &&
                      output.find("【验证失败的授权列表】") == std::string::npos,
                  "show info should not render auto-submit summary");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    Domain domain = MakeStartDomain("user-show-all");
    domain.public_key = show_key_pair.public_key;
    DomainInstance instance =
        MakeDeleteInstance("inst-show-all", "user-show-all", "/mnt/show-all", "展示测试 all",
                           "运行中", "{\"trammel_domain_id\":\"2201\"}");
    FileItem white_item;
    white_item.file_code = "white-all-file";
    white_item.file_name = "white-all-app";
    white_item.file_path = "/opt/white-all-app";
    white_item.file_hash = all_whitelist_hash;
    white_item.file_size = 5120;
    FileItem export_item;
    export_item.file_code = "export-all-file";
    export_item.file_name = "export-all.txt";
    export_item.file_path = "/exports/export-all.txt";
    export_item.file_hash = all_export_hash;
    export_item.file_size = 4096;
    Audit whitelist_audit =
        MakeAudit("apply-white-all", 1, instance.instance_code, instance.domain_code,
                  "user-show-all", "已授权", {white_item}, "2026-04-02T13:00:00.000+08:00");
    Audit export_audit =
        MakeAudit("apply-export-all", 2, instance.instance_code, instance.domain_code,
                  "user-show-all", "已授权", {export_item}, "2026-04-02T13:02:00.000+08:00");
    CHECK_OR_FAIL(SeedShowFixture("user-show-all", "token-show-all", domain, instance,
                                  {whitelist_audit, export_audit}),
                  "show all fixture should seed");

    int file_calls = 0;
    int proc_calls = 0;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_file_whitelist = [&](const std::string&, const std::string&, std::string& error) {
      ++file_calls;
      error.clear();
      return true;
    };
    hooks.add_proc_whitelist = [&](int, const std::string&, const std::string&,
                                   std::string& error) {
      ++proc_calls;
      error.clear();
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-show-all");
    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureShowOutput(options, &rc);

    CHECK_OR_FAIL(rc == 0, "show all should succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 7,
                  "show all should refresh detail, whitelist and export applies");
    CHECK_OR_FAIL(file_calls == 1 && proc_calls == 1,
                  "show all should auto-submit both whitelist and export applies");
    CHECK_OR_FAIL(output.find("应用白名单") != std::string::npos &&
                      output.find("文件导出申请") != std::string::npos,
                  "show all should render both sections");
    CHECK_OR_FAIL(output.find("【验证成功的授权列表】") != std::string::npos &&
                      output.find("apply-white-all") != std::string::npos &&
                      output.find("apply-export-all") != std::string::npos,
                  "show all should summarize both whitelist and export successes");
    CHECK_OR_FAIL(output.find("暂无验证失败的授权项。") != std::string::npos,
                  "show all should print empty failure summary when all submits succeed");
    CHECK_OR_FAIL(output.find("【验证成功的授权项可继续后续业务流程。】") != std::string::npos,
                  "show all should print success follow-up hint");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after show all");
    auto persisted_whitelist = db.GetAuditByApplyCode("apply-white-all");
    auto persisted_export = db.GetAuditByApplyCode("apply-export-all");
    CHECK_OR_FAIL(persisted_whitelist != nullptr && !persisted_whitelist->file_items.empty() &&
                      persisted_whitelist->file_items.front().kernel_submitted,
                  "show all should persist whitelist kernel_submitted");
    CHECK_OR_FAIL(persisted_export != nullptr && !persisted_export->file_items.empty() &&
                      persisted_export->file_items.front().kernel_submitted,
                  "show all should persist export kernel_submitted");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    Domain domain = MakeStartDomain("user-show-arrears-info");
    domain.public_key = show_key_pair.public_key;
    DomainInstance instance =
        MakeDeleteInstance("inst-show-arrears-info", "user-show-arrears-info",
                           "/mnt/show-arrears-info", "展示测试 arrears info", "运行中");
    CHECK_OR_FAIL(
        SeedShowFixture("user-show-arrears-info", "token-show-arrears-info", domain, instance, {}),
        "arrears show fixture should seed");

    ScopedEnvVar arrears_code("DV_TEST_ARREARS_RESULT_CODE", "602");
    ScopedEnvVar arrears_desc("DV_TEST_ARREARS_RESULT_DESC", "账号欠费停服，操作受限");

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string info_output = CaptureParserOutput(
        {"dv", "instance", "show", "inst-show-arrears-info", "--section", "info"}, &rc);
    CHECK_OR_FAIL(rc == 0, "show info should bypass arrears check");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "show info under arrears should still call instance detail");
    CHECK_OR_FAIL(info_output.find("安全域实例详情") != std::string::npos,
                  "show info under arrears should still render detail");

    const std::string whitelist_output = CaptureParserOutput(
        {"dv", "instance", "show", "inst-show-arrears-info", "--section", "whitelist"}, &rc);
    CHECK_OR_FAIL(rc == 1, "show whitelist should be blocked by arrears");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 1,
                  "show whitelist under arrears should not call instance detail");
    CHECK_OR_FAIL(whitelist_output.find("账号欠费停服，操作受限") != std::string::npos,
                  "show whitelist under arrears should explain the block");
  }

  {
    SmokeFixture fixture;
    CHECK_OR_FAIL(fixture.ready, "smoke fixture should prepare HOME");
    Domain domain = MakeStartDomain("user-show-whitelist-fail");
    domain.public_key = show_key_pair.public_key;
    DomainInstance instance =
        MakeDeleteInstance("inst-show-whitelist-fail", "user-show-whitelist-fail",
                           "/mnt/show-whitelist-fail", "展示测试 whitelist fail", "运行中");
    FileItem whitelist_item;
    whitelist_item.file_code = "white-fail-file";
    whitelist_item.file_name = "white-fail-app";
    whitelist_item.file_path = "/opt/app/white-fail-app";
    whitelist_item.file_hash = whitelist_hash;
    whitelist_item.file_size = 2048;
    Audit audit = MakeAudit("apply-white-fail", 1, instance.instance_code, instance.domain_code,
                            "user-show-whitelist-fail", "已授权", {whitelist_item},
                            "2026-04-02T14:00:00.000+08:00");
    CHECK_OR_FAIL(SeedShowFixture("user-show-whitelist-fail", "token-show-whitelist-fail", domain,
                                  instance, {audit}),
                  "whitelist fail show fixture should seed");

    int proc_calls = 0;
    instance_commands::internal::SubmitHooks hooks;
    hooks.add_proc_whitelist = [&](int, const std::string&, const std::string&,
                                   std::string& error) {
      ++proc_calls;
      error.clear();
      return true;
    };
    ScopedSubmitHooks scoped_hooks(hooks);

    CommandOptions options;
    options.positional_args.push_back("inst-show-whitelist-fail");
    options.options["section"] = "whitelist";

    const size_t request_count_before = server.requests().size();
    int rc = 0;
    const std::string output = CaptureShowOutput(options, &rc);
    CHECK_OR_FAIL(rc == 0, "whitelist fail show should still succeed");
    CHECK_OR_FAIL(server.requests().size() == request_count_before + 4,
                  "whitelist fail show should still refresh remote state");
    CHECK_OR_FAIL(proc_calls == 0,
                  "whitelist fail show should not call kernel submit when trammel id is missing");
    CHECK_OR_FAIL(output.find("暂无验证成功的授权项。") != std::string::npos,
                  "whitelist fail show should print empty success summary");
    CHECK_OR_FAIL(output.find("【验证失败的授权列表】") != std::string::npos &&
                      output.find("apply-white-fail") != std::string::npos &&
                      output.find("实例缺少有效的 trammel_domain_id") != std::string::npos,
                  "whitelist fail show should summarize the missing trammel id failure");
    CHECK_OR_FAIL(output.find("【验证成功的授权项可继续后续业务流程。】") == std::string::npos,
                  "whitelist fail show should not print success hint without successes");

    Database& db = Database::GetInstance();
    CHECK_OR_FAIL(db.Open(), "database should reopen after whitelist fail show");
    auto persisted_audit = db.GetAuditByApplyCode("apply-white-fail");
    CHECK_OR_FAIL(persisted_audit != nullptr && !persisted_audit->file_items.empty() &&
                      !persisted_audit->file_items.front().kernel_submitted,
                  "whitelist fail show should keep audit retryable");
  }

  return 0;
}
