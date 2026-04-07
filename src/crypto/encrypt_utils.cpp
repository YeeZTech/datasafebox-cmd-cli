#include "encrypt_utils.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>

#include <core/byte.h>
#include <crypto/stdeth.h>
#include <openssl/evp.h>
#include <toolkit/sealer.h>
#include <toolkit/terminus.h>

#include "net/sentry_client.h"

namespace fs = std::filesystem;

namespace encrypt_utils {

namespace {
void ReportDirectError(const std::string& message) {
  std::cerr << message << std::endl;
  sentry_client::CaptureError(message);
}

std::string Base64EncodeBytes(const ycrypto::bytes& input) {
  if (input.empty()) {
    return "";
  }
  if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return "";
  }

  const auto OutLen = 4 * ((input.size() + 2) / 3);
  std::string out;
  out.resize(OutLen);

  int produced = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(&out[0]), input.data(),
                                 static_cast<int>(input.size()));
  if (produced <= 0) {
    return "";
  }
  out.resize(static_cast<size_t>(produced));
  return out;
}

bool Base64DecodeBytes(const std::string& encoded, ycrypto::bytes& out, std::string& error) {
  out = ycrypto::bytes();
  error.clear();

  if (encoded.empty()) {
    error = "base64字符串为空";
    return false;
  }
  if (encoded.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    error = "base64字符串过长";
    return false;
  }

  std::string decoded;
  decoded.resize(encoded.size());
  int len = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(&decoded[0]),
                            reinterpret_cast<const unsigned char*>(encoded.data()),
                            static_cast<int>(encoded.size()));
  if (len < 0) {
    error = "base64 decode failed";
    return false;
  }

  size_t padding = 0;
  if (!encoded.empty() && encoded.back() == '=') padding++;
  if (encoded.size() > 1 && encoded[encoded.size() - 2] == '=') padding++;
  size_t final_len = static_cast<size_t>(len);
  if (padding <= final_len) {
    final_len -= padding;
  }
  decoded.resize(final_len);
  out = ycrypto::bytes(decoded.data(), decoded.size());
  if (out.empty()) {
    error = "base64 decode result empty";
    return false;
  }
  return true;
}
}  // namespace

std::string StripHexPrefix(const std::string& value) {
  if (value.size() >= 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X')) {
    return value.substr(2);
  }
  return value;
}

bool BuildApproveSign(const std::string& private_key_hex, const std::string& file_hash_hex,
                      std::string& approve_sign, std::string& error) {
  approve_sign.clear();
  error.clear();

  if (private_key_hex.empty()) {
    error = "privateKey为空";
    return false;
  }
  if (file_hash_hex.empty()) {
    error = "fileHash为空";
    return false;
  }

  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
    std::string normalized_private_key = StripHexPrefix(private_key_hex);
    std::string normalized_file_hash = StripHexPrefix(file_hash_hex);
    ycrypto::bytes private_key_bytes =
        ycrypto::hex_bytes(normalized_private_key.c_str(), normalized_private_key.size())
            .as<ycrypto::bytes>();
    ycrypto::bytes file_hash_bytes =
        ycrypto::hex_bytes(normalized_file_hash.c_str(), normalized_file_hash.size())
            .as<ycrypto::bytes>();
    ycrypto::bytes signature =
        ycrypto::sign_message(crypto_ptr.get(), file_hash_bytes, private_key_bytes);
    if (signature.empty()) {
      error = "sign_message返回空签名";
      return false;
    }
    auto signature_hex = signature.as<ycrypto::hex_bytes>();
    approve_sign.assign(reinterpret_cast<const char*>(signature_hex.data()), signature_hex.size());
    approve_sign = StripHexPrefix(approve_sign);
    if (approve_sign.empty()) {
      error = "签名hex结果为空";
      return false;
    }
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

bool VerifyApproveSign(const std::string& approve_sig_hex, const std::string& file_hash_hex,
                       const std::string& public_key_hex, std::string& error) {
  error.clear();

  if (approve_sig_hex.empty()) {
    error = "approveSig为空";
    return false;
  }
  if (file_hash_hex.empty()) {
    error = "fileHash为空";
    return false;
  }
  if (public_key_hex.empty()) {
    error = "publicKey为空";
    return false;
  }

  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
    std::string normalized_sig = StripHexPrefix(approve_sig_hex);
    std::string normalized_file_hash = StripHexPrefix(file_hash_hex);
    std::string normalized_public_key = StripHexPrefix(public_key_hex);
    ycrypto::bytes signature_bytes =
        ycrypto::hex_bytes(normalized_sig.c_str(), normalized_sig.size()).as<ycrypto::bytes>();
    ycrypto::bytes file_hash_bytes =
        ycrypto::hex_bytes(normalized_file_hash.c_str(), normalized_file_hash.size())
            .as<ycrypto::bytes>();
    ycrypto::bytes public_key_bytes =
        ycrypto::hex_bytes(normalized_public_key.c_str(), normalized_public_key.size())
            .as<ycrypto::bytes>();
    if (signature_bytes.empty()) {
      error = "approveSig解析结果为空";
      return false;
    }
    if (file_hash_bytes.empty()) {
      error = "fileHash解析结果为空";
      return false;
    }
    if (public_key_bytes.empty()) {
      error = "publicKey解析结果为空";
      return false;
    }
    if (!ycrypto::verify_message_signature(crypto_ptr.get(), signature_bytes, file_hash_bytes,
                                           public_key_bytes)) {
      error = "签名验证不通过";
      return false;
    }
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

KeyPair GenerateKeyPair() {
  KeyPair result;

  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
    ycrypto::bytes skey, pkey;
    ycrypto::generate_ecc_private_key_and_public_key(crypto_ptr.get(), skey, pkey);

    // Convert to hex strings
    auto hex_skey = skey.as<ycrypto::hex_bytes>();
    auto hex_pkey = pkey.as<ycrypto::hex_bytes>();

    result.private_key =
        std::string(reinterpret_cast<const char*>(hex_skey.data()), hex_skey.size());
    result.public_key =
        std::string(reinterpret_cast<const char*>(hex_pkey.data()), hex_pkey.size());

    // Remove "0x" prefix if present
    if (result.private_key.substr(0, 2) == "0x") {
      result.private_key = result.private_key.substr(2);
    }
    if (result.public_key.substr(0, 2) == "0x") {
      result.public_key = result.public_key.substr(2);
    }
  } catch (const std::exception& e) {
    ReportDirectError("Error generating key pair: " + std::string(e.what()));
  }

  return result;
}

int EncryptFile(const std::string& input_path, const std::string& output_path,
                const std::string& pub_key) {
  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();

    // Convert pubKey from hex string to bytes
    ycrypto::hex_bytes pub_key_hex(pub_key.c_str(), pub_key.size());
    ycrypto::bytes public_key = pub_key_hex.as<ycrypto::bytes>();

    // Prepare data hash output
    ycrypto::bytes data_hash;

    // Call seal_file function
    uint32_t ret =
        ycrypto::seal_file(crypto_ptr.get(), public_key, input_path, output_path, data_hash);

    return static_cast<int>(ret);
  } catch (const std::exception& e) {
    ReportDirectError("Encryption error: " + std::string(e.what()));
    return 1;
  }
}

int DecryptFile(const std::string& sealed_file_path, const std::string& output_path,
                const std::string& private_key) {
  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();

    // Convert privateKey from hex string to bytes
    ycrypto::hex_bytes private_key_hex(private_key.c_str(), private_key.size());
    ycrypto::bytes priv_key = private_key_hex.as<ycrypto::bytes>();

    // Prepare data hash output
    ycrypto::bytes data_hash;

    // Call unseal_file function
    uint32_t ret =
        ycrypto::unseal_file(crypto_ptr.get(), priv_key, sealed_file_path, output_path, data_hash);

    return static_cast<int>(ret);
  } catch (const std::exception& e) {
    ReportDirectError("Decryption error: " + std::string(e.what()));
    return 1;
  }
}

bool EncryptTextForAuthUserId(const std::string& plaintext, const std::string& auth_user_id,
                              std::string& ciphertext_base64, std::string& error) {
  ciphertext_base64.clear();
  error.clear();

  if (plaintext.empty()) {
    error = "plaintext empty";
    return false;
  }
  if (auth_user_id.empty()) {
    error = "authUserId empty";
    return false;
  }

  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();

    ycrypto::bytes auth_user_id_bytes(auth_user_id.data(), auth_user_id.size());
    ycrypto::bytes user_id_hash = ycrypto::hash_256(crypto_ptr.get(), auth_user_id_bytes);
    if (user_id_hash.empty()) {
      error = "hash_256 returned empty result";
      return false;
    }

    ycrypto::bytes public_key = crypto_ptr->gen_ecc_public_key_from_private_key(user_id_hash);
    if (public_key.empty()) {
      error = "derived public key is empty";
      return false;
    }

    ycrypto::bytes plaintext_bytes(plaintext.data(), plaintext.size());
    ycrypto::bytes cipher = ycrypto::ecc_encrypt(crypto_ptr.get(), plaintext_bytes, public_key);
    if (cipher.empty()) {
      error = "ecc_encrypt returned empty result";
      return false;
    }

    ciphertext_base64 = Base64EncodeBytes(cipher);
    if (ciphertext_base64.empty()) {
      error = "cipher base64 encoding returned empty result";
      return false;
    }
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

bool DecryptTextForAuthUserId(const std::string& ciphertext_base64, const std::string& auth_user_id,
                              std::string& plaintext, std::string& error) {
  plaintext.clear();
  error.clear();

  if (ciphertext_base64.empty()) {
    error = "ciphertext empty";
    return false;
  }
  if (auth_user_id.empty()) {
    error = "authUserId empty";
    return false;
  }

  ycrypto::bytes cipher;
  if (!Base64DecodeBytes(ciphertext_base64, cipher, error)) {
    return false;
  }

  try {
    auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();

    ycrypto::bytes auth_user_id_bytes(auth_user_id.data(), auth_user_id.size());
    ycrypto::bytes user_id_hash = ycrypto::hash_256(crypto_ptr.get(), auth_user_id_bytes);
    if (user_id_hash.empty()) {
      error = "hash_256 returned empty result";
      return false;
    }

    ycrypto::bytes plain_bytes = ycrypto::ecc_decrypt(crypto_ptr.get(), cipher, user_id_hash);
    if (plain_bytes.empty()) {
      error = "ecc_decrypt returned empty result";
      return false;
    }

    plaintext.assign(reinterpret_cast<const char*>(plain_bytes.data()), plain_bytes.size());
    return true;
  } catch (const std::exception& e) {
    error = e.what();
    return false;
  }
}

int CopyFile(const std::string& source_path, const std::string& dest_path) {
  try {
    // Ensure destination directory exists
    fs::path dest_dir = fs::path(dest_path).parent_path();
    if (!dest_dir.empty() && !fs::exists(dest_dir)) {
      fs::create_directories(dest_dir);
    }

    // Copy the file
    fs::copy_file(source_path, dest_path, fs::copy_options::overwrite_existing);
    return 0;
  } catch (const std::exception& e) {
    ReportDirectError("File copy error: " + std::string(e.what()));
    return 1;
  }
}

std::string EnsureUniquePath(const std::string& desired_path) {
  if (desired_path.empty()) {
    return desired_path;
  }

  fs::path file_path(desired_path);
  if (!fs::exists(file_path)) {
    return desired_path;
  }

  std::string dir_path = file_path.parent_path().string();
  std::string file_name = file_path.filename().string();
  std::string extension = file_path.extension().string();
  std::string base_name = file_path.stem().string();

  int counter = 1;
  std::string candidate_path = desired_path;

  while (fs::exists(candidate_path)) {
    std::string numbered_name;
    if (extension.empty()) {
      numbered_name = base_name + " (" + std::to_string(counter) + ")";
    } else {
      numbered_name = base_name + " (" + std::to_string(counter) + ")" + extension;
    }
    candidate_path = (fs::path(dir_path) / numbered_name).string();
    counter++;
  }

  return candidate_path;
}

std::string GenerateSealedPath(const std::string& original_path, const std::string& output_dir) {
  fs::path input_path(original_path);
  std::string file_name = input_path.filename().string();

  fs::path out_dir = output_dir.empty() ? input_path.parent_path() : fs::path(output_dir);
  std::string initial_path = (out_dir / (file_name + ".sealed")).string();

  if (!fs::exists(initial_path)) {
    return initial_path;
  }

  // Generate unique name like "file (1).ext.sealed"
  std::string extension = input_path.extension().string();
  std::string base_name = input_path.stem().string();

  int counter = 1;
  while (true) {
    std::string numbered_name;
    if (extension.empty()) {
      numbered_name = base_name + " (" + std::to_string(counter) + ").sealed";
    } else {
      numbered_name = base_name + " (" + std::to_string(counter) + ")" + extension + ".sealed";
    }
    std::string candidate_path = (out_dir / numbered_name).string();
    if (!fs::exists(candidate_path)) {
      return candidate_path;
    }
    counter++;
  }
}

}  // namespace encrypt_utils
