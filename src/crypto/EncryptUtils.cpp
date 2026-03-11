#include "EncryptUtils.h"
#include <fstream>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <openssl/evp.h>

#include <toolkit/sealer.h>
#include <toolkit/terminus.h>
#include <crypto/stdeth.h>
#include <core/byte.h>

namespace fs = std::filesystem;

namespace EncryptUtils {

namespace {
std::string base64EncodeBytes(const ycrypto::bytes& input) {
    if (input.empty()) {
        return "";
    }
    if (input.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return "";
    }

    const auto outLen = 4 * ((input.size() + 2) / 3);
    std::string out;
    out.resize(outLen);

    int produced = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(&out[0]),
                                   input.data(),
                                   static_cast<int>(input.size()));
    if (produced <= 0) {
        return "";
    }
    out.resize(static_cast<size_t>(produced));
    return out;
}
} // namespace

KeyPair generateKeyPair() {
    KeyPair result;
    
    try {
        auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
        ycrypto::bytes skey, pkey;
        ycrypto::generate_ecc_private_key_and_public_key(crypto_ptr.get(), skey, pkey);
        
        // Convert to hex strings
        auto hex_skey = skey.as<ycrypto::hex_bytes>();
        auto hex_pkey = pkey.as<ycrypto::hex_bytes>();
        
        result.privateKey = std::string((const char*)hex_skey.data(), hex_skey.size());
        result.publicKey = std::string((const char*)hex_pkey.data(), hex_pkey.size());
        
        // Remove "0x" prefix if present
        if (result.privateKey.substr(0, 2) == "0x") {
            result.privateKey = result.privateKey.substr(2);
        }
        if (result.publicKey.substr(0, 2) == "0x") {
            result.publicKey = result.publicKey.substr(2);
        }
    } catch (const std::exception& e) {
        std::cerr << "Error generating key pair: " << e.what() << std::endl;
    }
    
    return result;
}

int encryptFile(const std::string& inputPath,
                const std::string& outputPath,
                const std::string& pubKey) {
    try {
        auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
        
        // Convert pubKey from hex string to bytes
        ycrypto::hex_bytes pubKeyHex(pubKey.c_str(), pubKey.size());
        ycrypto::bytes publicKey = pubKeyHex.as<ycrypto::bytes>();
        
        // Prepare data hash output
        ycrypto::bytes dataHash;
        
        // Call seal_file function
        uint32_t ret = ycrypto::seal_file(
            crypto_ptr.get(),
            publicKey,
            inputPath,
            outputPath,
            dataHash
        );
        
        return static_cast<int>(ret);
    } catch (const std::exception& e) {
        std::cerr << "Encryption error: " << e.what() << std::endl;
        return 1;
    }
}

int decryptFile(const std::string& sealedFilePath,
                const std::string& outputPath,
                const std::string& privateKey) {
    try {
        auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
        
        // Convert privateKey from hex string to bytes
        ycrypto::hex_bytes privateKeyHex(privateKey.c_str(), privateKey.size());
        ycrypto::bytes privKey = privateKeyHex.as<ycrypto::bytes>();
        
        // Prepare data hash output
        ycrypto::bytes dataHash;
        
        // Call unseal_file function
        uint32_t ret = ycrypto::unseal_file(
            crypto_ptr.get(),
            privKey,
            sealedFilePath,
            outputPath,
            dataHash
        );
        
        return static_cast<int>(ret);
    } catch (const std::exception& e) {
        std::cerr << "Decryption error: " << e.what() << std::endl;
        return 1;
    }
}

bool encryptTextForAuthUserId(const std::string& plaintext,
                              const std::string& authUserId,
                              std::string& ciphertextHex,
                              std::string& error) {
    ciphertextHex.clear();
    error.clear();

    if (plaintext.empty()) {
        error = "plaintext empty";
        return false;
    }
    if (authUserId.empty()) {
        error = "authUserId empty";
        return false;
    }

    try {
        auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();

        ycrypto::bytes authUserIdBytes(authUserId.data(), authUserId.size());
        ycrypto::bytes userIdHash = ycrypto::hash_256(crypto_ptr.get(), authUserIdBytes);
        if (userIdHash.empty()) {
            error = "hash_256 returned empty result";
            return false;
        }

        ycrypto::bytes publicKey = crypto_ptr->gen_ecc_public_key_from_private_key(userIdHash);
        if (publicKey.empty()) {
            error = "derived public key is empty";
            return false;
        }

        ycrypto::bytes plaintextBytes(plaintext.data(), plaintext.size());
        ycrypto::bytes cipher = ycrypto::ecc_encrypt(crypto_ptr.get(), plaintextBytes, publicKey);
        if (cipher.empty()) {
            error = "ecc_encrypt returned empty result";
            return false;
        }

        ciphertextHex = base64EncodeBytes(cipher);
        if (ciphertextHex.empty()) {
            error = "cipher base64 encoding returned empty result";
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

int copyFile(const std::string& sourcePath, const std::string& destPath) {
    try {
        // Ensure destination directory exists
        fs::path destDir = fs::path(destPath).parent_path();
        if (!destDir.empty() && !fs::exists(destDir)) {
            fs::create_directories(destDir);
        }
        
        // Copy the file
        fs::copy_file(sourcePath, destPath, fs::copy_options::overwrite_existing);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "File copy error: " << e.what() << std::endl;
        return 1;
    }
}

std::string ensureUniquePath(const std::string& desiredPath) {
    if (desiredPath.empty()) {
        return desiredPath;
    }
    
    fs::path filePath(desiredPath);
    if (!fs::exists(filePath)) {
        return desiredPath;
    }
    
    std::string dirPath = filePath.parent_path().string();
    std::string fileName = filePath.filename().string();
    std::string extension = filePath.extension().string();
    std::string baseName = filePath.stem().string();
    
    int counter = 1;
    std::string candidatePath = desiredPath;
    
    while (fs::exists(candidatePath)) {
        std::string numberedName;
        if (extension.empty()) {
            numberedName = baseName + " (" + std::to_string(counter) + ")";
        } else {
            numberedName = baseName + " (" + std::to_string(counter) + ")" + extension;
        }
        candidatePath = (fs::path(dirPath) / numberedName).string();
        counter++;
    }
    
    return candidatePath;
}

std::string generateSealedPath(const std::string& originalPath,
                               const std::string& outputDir) {
    fs::path inputPath(originalPath);
    std::string fileName = inputPath.filename().string();
    
    fs::path outDir = outputDir.empty() ? inputPath.parent_path() : fs::path(outputDir);
    std::string initialPath = (outDir / (fileName + ".sealed")).string();
    
    if (!fs::exists(initialPath)) {
        return initialPath;
    }
    
    // Generate unique name like "file (1).ext.sealed"
    std::string extension = inputPath.extension().string();
    std::string baseName = inputPath.stem().string();
    
    int counter = 1;
    while (true) {
        std::string numberedName;
        if (extension.empty()) {
            numberedName = baseName + " (" + std::to_string(counter) + ").sealed";
        } else {
            numberedName = baseName + " (" + std::to_string(counter) + ")" + extension + ".sealed";
        }
        std::string candidatePath = (outDir / numberedName).string();
        if (!fs::exists(candidatePath)) {
            return candidatePath;
        }
        counter++;
    }
}

} // namespace EncryptUtils
