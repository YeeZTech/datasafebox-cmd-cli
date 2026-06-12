#ifndef DATASAFEBOX_CMD_CLI_SRC_SERVICES_DOMAIN_KEY_SERVICE_H_
#define DATASAFEBOX_CMD_CLI_SRC_SERVICES_DOMAIN_KEY_SERVICE_H_

#include <string>

#include "db/database.h"
#include "net/api_client.h"

namespace services {

// Resolution and decryption of domain private keys: the OpenBao-encrypted stored key and the
// per-user forwarded key (skey) embedded in instance details.
class DomainKeyService {
 public:
  DomainKeyService(Database& db, api_client::Client& api) : db_(db), api_(api) {}

  // Decrypts the OpenBao-encrypted private key cached on the domain record.
  bool ResolveStoredDomainPrivateKeyHex(const std::string& token, const Domain& domain,
                                        std::string& private_key_hex, std::string& error);

  // Backfills domain.creator from the backend when the local cache lacks it.
  bool EnsureDomainCreatorForForwardedSkey(const std::string& token,
                                           const std::string& current_user, Domain* domain,
                                           std::string& error);

  // Decrypts a forwarded skey with the recipient's key and re-encodes it as hex.
  static bool DecryptForwardedSkeyToPrivateKeyHex(const std::string& forwarded_skey,
                                                  const std::string& auth_user_id,
                                                  std::string& private_key_hex, std::string& error);

  // The auth_user_id a forwarded skey was encrypted for: creator + domain_code.
  static bool ResolveDomainCreatorAuthUserId(const Domain& domain, std::string& auth_user_id,
                                             std::string& error);

 private:
  Database& db_;
  api_client::Client& api_;
};

}  // namespace services

#endif  // DATASAFEBOX_CMD_CLI_SRC_SERVICES_DOMAIN_KEY_SERVICE_H_
