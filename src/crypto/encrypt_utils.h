#ifndef DATASAFEBOX_CMD_CLI_SRC_CRYPTO_ENCRYPT_UTILS_H_
#define DATASAFEBOX_CMD_CLI_SRC_CRYPTO_ENCRYPT_UTILS_H_

#include <string>
#include <vector>

namespace encrypt_utils {

// Key pair structure
struct KeyPair {
  std::string private_key;  // Hex string
  std::string public_key;   // Hex string
};

// Generate ECC key pair (private key and public key)
// Returns KeyPair with hex-encoded keys
KeyPair GenerateKeyPair();

// Remove optional 0x/0X prefix from a hex string.
std::string StripHexPrefix(const std::string& value);

// Sign a hex-encoded file hash with a hex-encoded private key.
// approve_sign returns a hex string without 0x prefix.
bool BuildApproveSign(const std::string& private_key_hex, const std::string& file_hash_hex,
                      std::string& approve_sign, std::string& error);

// Verify a hex-encoded approve signature against a hex-encoded file hash
// using a hex-encoded public key.
bool VerifyApproveSign(const std::string& approve_sig_hex, const std::string& file_hash_hex,
                       const std::string& public_key_hex, std::string& error);

// Encrypt (seal) a file using public key
// input_path: path to the file to encrypt
// output_path: path for the encrypted output file (will have .sealed extension)
// pub_key: hex string of the domain's public key
// Returns 0 on success, non-zero error code on failure
int EncryptFile(const std::string& input_path, const std::string& output_path,
                const std::string& pub_key);

// Decrypt (unseal) a file using private key
// sealed_file_path: path to the encrypted .sealed file
// output_path: path for the decrypted output file
// private_key: hex string of the domain's private key
// Returns 0 on success, non-zero error code on failure
int DecryptFile(const std::string& sealed_file_path, const std::string& output_path,
                const std::string& private_key);

// Encrypt plaintext for a domain owner identified by auth_user_id.
// ciphertext_base64 returns an ASCII base64 string suitable for JSON transport.
bool EncryptTextForAuthUserId(const std::string& plaintext, const std::string& auth_user_id,
                              std::string& ciphertext_base64, std::string& error);

// Decrypt base64 ciphertext for a domain owner identified by auth_user_id.
// plaintext may contain arbitrary binary bytes.
bool DecryptTextForAuthUserId(const std::string& ciphertext_base64, const std::string& auth_user_id,
                              std::string& plaintext, std::string& error);

// Copy a file to a destination directory
// source_path: path to the source file
// dest_path: path for the destination file
// Returns 0 on success, non-zero error code on failure
int CopyFile(const std::string& source_path, const std::string& dest_path);

// Generate a unique output path if the file already exists
// Adds (1), (2), etc. before the extension if needed
std::string EnsureUniquePath(const std::string& desired_path);

// Generate sealed file path with unique naming
std::string GenerateSealedPath(const std::string& original_path, const std::string& output_dir);

}  // namespace encrypt_utils

#endif  // DATASAFEBOX_CMD_CLI_SRC_CRYPTO_ENCRYPT_UTILS_H_
