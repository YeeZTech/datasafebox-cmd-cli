#include "EncryptUtils.h"
#include <fstream>
#include <filesystem>
#include <iostream>
#include <memory>

#if YCRYPTO_AVAILABLE
#include <toolkit/sealer.h>
#include <crypto/stdeth.h>
#include <core/byte.h>
#endif

namespace fs = std::filesystem;

namespace EncryptUtils {

bool isAvailable() {
#if YCRYPTO_AVAILABLE
    return true;
#else
    return false;
#endif
}

KeyPair generateKeyPair() {
    KeyPair result;
    
#if YCRYPTO_AVAILABLE
    try {
        auto crypto_ptr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
        ycrypto::bytes skey, pkey;
        generate_ecc_private_key_and_public_key(crypto_ptr.get(), skey, pkey);
        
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
#endif
    
    return result;
}

int encryptFile(const std::string& inputPath,
                const std::string& outputPath,
                const std::string& pubKey) {
#if YCRYPTO_AVAILABLE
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
#else
    std::cerr << "Encryption library not available" << std::endl;
    return -1;
#endif
}

int decryptFile(const std::string& sealedFilePath,
                const std::string& outputPath,
                const std::string& privateKey) {
#if YCRYPTO_AVAILABLE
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
#else
    std::cerr << "Encryption library not available" << std::endl;
    return -1;
#endif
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
