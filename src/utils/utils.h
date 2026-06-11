#ifndef DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_
#define DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace utils {
// String utilities
std::string Trim(const std::string& str);
std::vector<std::string> Split(const std::string& str, char delimiter);
std::string Join(const std::vector<std::string>& vec, const std::string& delimiter);
std::string ToLower(const std::string& str);
bool TryParseInt(const std::string& value, int* out);
bool TryParseLongLong(const std::string& value, long long* out);
bool TryParseHexByte(const std::string& value, unsigned char* out);
bool ParsePositiveIntOption(const std::string& value, const std::string& option_name,
                            int default_value, int* out, std::string* error = nullptr);
size_t Utf8CodePointCount(const std::string& str);
bool ValidateMaxUtf8Length(const std::string& value, size_t max_chars,
                           const std::string& error_message, std::string* error = nullptr);
bool ValidateDomainName(const std::string& name, std::string* error = nullptr);

// Generate public key (mock implementation for CLI)
std::string GeneratePubKey();
std::string GenerateDomainId();

// Generate instance ID
std::string GenerateInstanceId();

// Status conversion
std::string StatusToDisplay(const std::string& status);
std::string PayerToDisplay(const std::string& payer);

// Date/time utilities
std::string GetCurrentTimestamp();

// File utilities
bool FileExists(const std::string& path);
long long GetFileSize(const std::string& path);
std::string GetFileName(const std::string& path);
std::string GetFileExtension(const std::string& path);
std::string Sha256File(const std::string& path);
bool ResolveRealPath(const std::string& input, std::string& output);
bool ResolveMountInfoForPath(const std::string& path, std::string& resolved_path,
                             std::string& mount_point, std::string& mount_source);
bool BuildDevicePathFromMountSource(const std::string& mount_source, std::string& device_path);
bool IsBlockDevice(const std::string& path);
// True when the block device is held by another device (e.g. an opened LUKS/device-mapper
// mapping), per /sys/class/block/<dev>/holders.
bool DeviceHasHolders(const std::string& device_path);
// Finds where a device is mounted, following device-mapper holders so an opened LUKS container
// resolves to the mount point of its mapper device.
bool FindMountPointForDevice(const std::string& device_path, std::string& mount_point);
bool GetBlockDeviceVolumeInfo(const std::string& device_path, std::string& volume_id,
                              long long& size_bytes);
// Resolve the directory root backing an instance disk value: a block-device value resolves to its
// current mount point (fails when unmounted); other values are treated as directory paths so
// records created before device-path support keep working.
bool ResolveDiskRootDir(const std::string& disk_value, std::string& root_dir, std::string& error);

// Path utilities
std::string NormalizePath(const std::string& path);
bool IsAbsolutePath(const std::string& path);

// Console input utilities
bool ExactInputMatches(const std::string& input, const std::string& expected);
bool ConfirmExactInput(const std::string& prompt, const std::string& expected);
std::string ReadPassword(const std::string& prompt);
}  // namespace utils

#endif  // DATASAFEBOX_CMD_CLI_SRC_UTILS_UTILS_H_
