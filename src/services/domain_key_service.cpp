#include "services/domain_key_service.h"

#include <exception>

#include <core/byte.h>

#include "crypto/encrypt_utils.h"
#include "utils/utils.h"

namespace services {
namespace {

bool LooksLikeOpenBaoCiphertext(const std::string& value) { return value.rfind("vault:", 0) == 0; }

}  // namespace

bool DomainKeyService::ResolveStoredDomainPrivateKeyHex(const std::string& token,
                                                        const Domain& domain,
                                                        std::string& private_key_hex,
                                                        std::string& error) {
  private_key_hex.clear();
  error.clear();

  if (domain.private_key.empty()) {
    error = "privateKey为空";
    return false;
  }
  if (!LooksLikeOpenBaoCiphertext(domain.private_key)) {
    error = "本地缓存中的安全域私钥不是 OpenBao 密文，不兼容旧版明文数据";
    return false;
  }
  if (!api_.OpenBaoDecryptText(token, domain.private_key, private_key_hex, error)) {
    if (error.empty()) {
      error = "调用 OpenBao 解密安全域私钥失败";
    }
    return false;
  }
  if (private_key_hex.empty()) {
    error = "解密后的安全域私钥为空";
    return false;
  }
  return true;
}

bool DomainKeyService::EnsureDomainCreatorForForwardedSkey(const std::string& token,
                                                           const std::string& current_user,
                                                           Domain* domain, std::string& error) {
  error.clear();
  (void)current_user;

  if (!domain) {
    error = "无法获取安全域详情";
    return false;
  }
  if (!domain->creator.empty()) {
    return true;
  }
  if (!api_.Enabled()) {
    error = "后端接口未启用，无法回填安全域创建者";
    return false;
  }
  if (token.empty()) {
    error = "未获取到token，无法回填安全域创建者";
    return false;
  }
  if (domain->domain_code.empty()) {
    error = "安全域缺少domainCode";
    return false;
  }

  auto detail_result = api_.DetailDomainInfo(token, domain->domain_code);
  if (!detail_result.ok) {
    error = "调用 /api/domain/detail 失败";
    if (!detail_result.error.empty()) {
      error += ": " + detail_result.error;
    }
    return false;
  }
  if (detail_result.auth_user_id.empty()) {
    error = "调用 /api/domain/detail 成功，但安全域创建者仍为空";
    return false;
  }

  domain->creator = detail_result.auth_user_id;
  domain->updated_at = utils::GetCurrentTimestamp();
  if (!db_.UpsertDomainCache(*domain)) {
    error = "已获取安全域创建者，但写入本地缓存失败";
    return false;
  }
  return true;
}

bool DomainKeyService::DecryptForwardedSkeyToPrivateKeyHex(const std::string& forwarded_skey,
                                                           const std::string& auth_user_id,
                                                           std::string& private_key_hex,
                                                           std::string& error) {
  private_key_hex.clear();
  error.clear();

  std::string decrypted_private_key;
  if (!encrypt_utils::DecryptTextForAuthUserId(forwarded_skey, auth_user_id, decrypted_private_key,
                                               error)) {
    return false;
  }

  try {
    ycrypto::bytes decrypted_private_key_bytes(decrypted_private_key.data(),
                                               decrypted_private_key.size());
    auto decrypted_private_key_hex = decrypted_private_key_bytes.as<ycrypto::hex_bytes>();
    private_key_hex.assign(reinterpret_cast<const char*>(decrypted_private_key_hex.data()),
                           decrypted_private_key_hex.size());
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }

  if (private_key_hex.empty()) {
    error = "解析后的私钥为空";
    return false;
  }
  return true;
}

bool DomainKeyService::ResolveDomainCreatorAuthUserId(const Domain& domain,
                                                      std::string& auth_user_id,
                                                      std::string& error) {
  auth_user_id.clear();
  error.clear();

  if (domain.creator.empty()) {
    error = "安全域创建者为空";
    return false;
  }
  if (domain.domain_code.empty()) {
    error = "安全域缺少domainCode";
    return false;
  }

  auth_user_id = domain.creator + domain.domain_code;
  return true;
}

}  // namespace services
