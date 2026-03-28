#ifndef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_H_

#include <map>
#include <string>
#include <vector>

#include "db/database.h"

namespace api_client {

class Client {
 public:
  static Client& Instance();

  bool Enabled() const;
  const std::string& BaseUrl() const;
  bool OpenBaoEncryptText(const std::string& token, const std::string& plaintext,
                          std::string& ciphertext, std::string& error);
  bool OpenBaoDecryptText(const std::string& token, const std::string& ciphertext,
                          std::string& plaintext, std::string& error);

  struct BackendResultMeta {
    int result_code = 0;
    std::string result_desc;

    bool IsAccountArrearsBlock() const { return result_code == 602; }
  };

#define DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_
#include "net/api_client_domain.h"
#include "net/api_client_instance.h"
#include "net/api_client_user.h"
#undef DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_CLASS_SCOPE_

 private:
  Client();

  struct ApiResponse {
    bool ok = false;
    long http_code = 0;
    std::string body;
    std::string error;
    BackendResultMeta backend_result;
  };

  ApiResponse Request(const std::string& method, const std::string& endpoint,
                      const std::string& body = "",
                      const std::vector<std::pair<std::string, std::string>>& query = {});
  ApiResponse RequestWithHeaders(const std::string& method, const std::string& endpoint,
                                 const std::string& body,
                                 const std::vector<std::pair<std::string, std::string>>& query,
                                 const std::vector<std::pair<std::string, std::string>>& headers,
                                 const std::string& content_type);
  ApiResponse HandleLocalUserInfoRequest(
      const std::vector<std::pair<std::string, std::string>>& headers);
  ApiResponse HandleLocalUserSearchRequest(
      const std::string& body, const std::vector<std::pair<std::string, std::string>>& headers);
  bool IsResponseSuccess(const ApiResponse& response) const;
  std::string BuildUrl(const std::string& endpoint,
                       const std::vector<std::pair<std::string, std::string>>& query) const;

  std::string base_url_;
  bool enabled_;
};

}  // namespace api_client

#endif  // DATASAFEBOX_CMD_CLI_SRC_NET_API_CLIENT_H_
