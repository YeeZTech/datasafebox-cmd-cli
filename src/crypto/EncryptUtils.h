#ifndef ENCRYPT_UTILS_H
#define ENCRYPT_UTILS_H

#include <string>
#include <vector>

namespace EncryptUtils {

// Key pair structure
struct KeyPair {
    std::string privateKey;  // Hex string
    std::string publicKey;   // Hex string
};

// Generate ECC key pair (private key and public key)
// Returns KeyPair with hex-encoded keys
KeyPair generateKeyPair();

// Remove optional 0x/0X prefix from a hex string.
std::string stripHexPrefix(const std::string& value);

// Sign a hex-encoded file hash with a hex-encoded private key.
// approveSign returns a hex string without 0x prefix.
bool buildApproveSign(const std::string& privateKeyHex,
                      const std::string& fileHashHex,
                      std::string& approveSign,
                      std::string& error);

// Verify a hex-encoded approve signature against a hex-encoded file hash
// using a hex-encoded public key.
bool verifyApproveSign(const std::string& approveSigHex,
                       const std::string& fileHashHex,
                       const std::string& publicKeyHex,
                       std::string& error);

// Encrypt (seal) a file using public key
// inputPath: path to the file to encrypt
// outputPath: path for the encrypted output file (will have .sealed extension)
// pubKey: hex string of the domain's public key
// Returns 0 on success, non-zero error code on failure
int encryptFile(const std::string& inputPath,
                const std::string& outputPath,
                const std::string& pubKey);

// Decrypt (unseal) a file using private key
// sealedFilePath: path to the encrypted .sealed file
// outputPath: path for the decrypted output file
// privateKey: hex string of the domain's private key
// Returns 0 on success, non-zero error code on failure
int decryptFile(const std::string& sealedFilePath,
                const std::string& outputPath,
                const std::string& privateKey);

// Encrypt plaintext for a domain owner identified by authUserId.
// ciphertextBase64 returns an ASCII base64 string suitable for JSON transport.
bool encryptTextForAuthUserId(const std::string& plaintext,
                              const std::string& authUserId,
                              std::string& ciphertextBase64,
                              std::string& error);

// Decrypt base64 ciphertext for a domain owner identified by authUserId.
// plaintext may contain arbitrary binary bytes.
bool decryptTextForAuthUserId(const std::string& ciphertextBase64,
                              const std::string& authUserId,
                              std::string& plaintext,
                              std::string& error);

// Copy a file to a destination directory
// sourcePath: path to the source file
// destPath: path for the destination file
// Returns 0 on success, non-zero error code on failure
int copyFile(const std::string& sourcePath,
             const std::string& destPath);

// Generate a unique output path if the file already exists
// Adds (1), (2), etc. before the extension if needed
std::string ensureUniquePath(const std::string& desiredPath);

// Generate sealed file path with unique naming
std::string generateSealedPath(const std::string& originalPath,
                               const std::string& outputDir);

} // namespace EncryptUtils

#endif // ENCRYPT_UTILS_H
