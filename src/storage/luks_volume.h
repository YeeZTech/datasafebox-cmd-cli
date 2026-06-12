#ifndef DATASAFEBOX_CMD_CLI_SRC_STORAGE_LUKS_VOLUME_H_
#define DATASAFEBOX_CMD_CLI_SRC_STORAGE_LUKS_VOLUME_H_

#include <string>

// Instance partitions are LUKS containers keyed by the domain private key; LUKS operations go
// through libcryptsetup in-process, so the key stays in memory and never reaches a child process
// or the command line. The key is passed as raw bytes (no trailing newline), matching the byte
// semantics of the previous `cryptsetup --key-file -` invocation, so disks formatted by older
// versions keep unlocking.
namespace storage {

std::string LuksMapperNameForInstance(const std::string& instance_code);
std::string LuksMapperPathForInstance(const std::string& instance_code);

bool IsLuksDevice(const std::string& device_path);
bool LuksFormatDevice(const std::string& device_path, const std::string& passphrase,
                      std::string& error);
bool LuksOpenDevice(const std::string& device_path, const std::string& mapper_name,
                    const std::string& passphrase, std::string& error);
bool LuksCloseMapping(const std::string& mapper_name, std::string& error);

}  // namespace storage

#endif  // DATASAFEBOX_CMD_CLI_SRC_STORAGE_LUKS_VOLUME_H_
