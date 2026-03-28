#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_HTTP_CLIENT_INTERNAL_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_HTTP_CLIENT_INTERNAL_H_

#include <string>
#include <utility>
#include <vector>

namespace api_client {
namespace internal {

using HeaderList = std::vector<std::pair<std::string, std::string>>;
using QueryList = std::vector<std::pair<std::string, std::string>>;

struct RawHttpRequest {
  std::string method;
  std::string url;
  std::string body;
  HeaderList headers;
  std::string content_type;
  long timeout_seconds = 10;
};

struct RawHttpResponse {
  bool ok = false;
  long http_code = 0;
  std::string body;
  std::string error;
};

std::string TrimTrailingSlashes(const std::string& input);
bool BuildUrlWithQuery(const std::string& base_url, const std::string& endpoint,
                       const QueryList& query, std::string* url, std::string* error);
RawHttpResponse ExecuteHttpRequest(const RawHttpRequest& request);

}  // namespace internal
}  // namespace api_client

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_HTTP_CLIENT_INTERNAL_H_
