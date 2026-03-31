#include <algorithm>
#include <atomic>
#include <cstring>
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

#include "net/http_client_internal.h"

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
      CapturedRequest request = ReadRequest(client_fd);
      requests_.push_back(request);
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
    std::string status_text = response.status_code == 200 ? "OK" : "ERROR";
    std::ostringstream stream;
    stream << "HTTP/1.1 " << response.status_code << " " << status_text << "\r\n";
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

}  // namespace

int main() {
  std::string url;
  std::string error;
  CHECK_OR_FAIL(api_client::internal::BuildUrlWithQuery(
                    "http://127.0.0.1:8080/", "/api/test",
                    {{"name", "alice bob"}, {"path", "/tmp/file"}}, &url, &error),
                "BuildUrlWithQuery should succeed");
  CHECK_OR_FAIL(url.find("name=alice%20bob") != std::string::npos,
                "BuildUrlWithQuery should encode spaces");
  CHECK_OR_FAIL(url.find("path=%2Ftmp%2Ffile") != std::string::npos,
                "BuildUrlWithQuery should encode slashes");

  MiniHttpServer server({{200, "{\"ok\":true}"}, {500, "{\"error\":\"bad\"}"}});
  CHECK_OR_FAIL(server.ok(), "failed to start local HTTP server");

  api_client::internal::RawHttpRequest request;
  request.method = "POST";
  request.url = server.BaseUrl() + "/echo?x=1";
  request.body = "{\"hello\":\"world\"}";
  request.headers.push_back({"X-Test", "abc"});
  request.content_type = "application/json";

  const api_client::internal::RawHttpResponse ok_response =
      api_client::internal::ExecuteHttpRequest(request);
  CHECK_OR_FAIL(ok_response.ok, "POST request should be treated as success");
  CHECK_OR_FAIL(ok_response.http_code == 200, "POST request should return HTTP 200");
  CHECK_OR_FAIL(ok_response.body == "{\"ok\":true}", "POST response body mismatch");

  api_client::internal::RawHttpRequest failing_request;
  failing_request.method = "GET";
  failing_request.url = server.BaseUrl() + "/fail";
  const api_client::internal::RawHttpResponse failed_response =
      api_client::internal::ExecuteHttpRequest(failing_request);
  CHECK_OR_FAIL(!failed_response.ok, "HTTP 500 should not be treated as success");
  CHECK_OR_FAIL(failed_response.http_code == 500, "HTTP 500 response code mismatch");
  CHECK_OR_FAIL(failed_response.body == "{\"error\":\"bad\"}", "HTTP 500 body mismatch");

  CHECK_OR_FAIL(server.requests().size() == 2, "server should capture both requests");
  CHECK_OR_FAIL(server.requests()[0].method == "POST", "captured POST method mismatch");
  CHECK_OR_FAIL(server.requests()[0].target == "/echo?x=1", "captured POST target mismatch");
  CHECK_OR_FAIL(server.requests()[0].headers.at("x-test") == "abc",
                "captured custom header mismatch");
  CHECK_OR_FAIL(server.requests()[0].headers.at("content-type") == "application/json",
                "captured content-type mismatch");
  CHECK_OR_FAIL(server.requests()[0].body == "{\"hello\":\"world\"}",
                "captured POST body mismatch");
  CHECK_OR_FAIL(server.requests()[1].method == "GET", "captured GET method mismatch");
  CHECK_OR_FAIL(server.requests()[1].target == "/fail", "captured GET target mismatch");

  return 0;
}
