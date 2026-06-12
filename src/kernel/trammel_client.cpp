#include "kernel/trammel_client.h"

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "crypto/encrypt_utils.h"
#include "kernel/trammel_dev.h"
#include "utils/utils.h"

namespace kernel {
namespace {

TrammelClient* test_override = nullptr;

bool ParseSha256Hex(const std::string& hash_hex, unsigned char out[TRAMMEL_HASH_LEN],
                    std::string& error) {
  error.clear();

  std::string normalized_hash = encrypt_utils::StripHexPrefix(hash_hex);
  if (normalized_hash.size() != TRAMMEL_HASH_LEN * 2) {
    error = "文件hash长度无效";
    return false;
  }

  for (size_t i = 0; i < TRAMMEL_HASH_LEN; ++i) {
    unsigned char byte = 0;
    if (!utils::TryParseHexByte(normalized_hash.substr(i * 2, 2), &byte)) {
      error = "文件hash不是有效的十六进制";
      return false;
    }
    out[i] = byte;
  }

  return true;
}

}  // namespace

bool TrammelDeviceClient::AddDomain(const std::string& path, int& domain_id, std::string& error) {
  error.clear();
  domain_id = 0;
  if (path.empty()) {
    error = "安全域磁盘路径为空";
    return false;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    error = "安全域磁盘路径过长";
    return false;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return false;
  }

  struct trammel_ioctl_add_domain req {};
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());

  int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_DOMAIN, &req);
  int saved_errno = errno;
  close(fd);
  if (rc <= 0) {
    error = "调用 TRAMMEL_IOCTL_ADD_DOMAIN 失败: " + std::string(std::strerror(saved_errno));
    return false;
  }

  domain_id = rc;
  return true;
}

bool TrammelDeviceClient::RemoveDomain(int domain_id, std::string& error) {
  error.clear();
  if (domain_id <= 0) {
    error = "内核域ID无效";
    return false;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return false;
  }

  struct trammel_ioctl_remove_domain req {};
  req.domain_id = static_cast<__s32>(domain_id);
  int rc = ioctl(fd, TRAMMEL_IOCTL_REMOVE_DOMAIN, &req);
  int saved_errno = errno;
  close(fd);
  // ESRCH means the domain is already gone; removal is idempotent.
  if (rc != 0 && saved_errno != ESRCH) {
    error = "调用 TRAMMEL_IOCTL_REMOVE_DOMAIN 失败: " + std::string(std::strerror(saved_errno));
    return false;
  }

  return true;
}

bool TrammelDeviceClient::AddFileWhitelist(const std::string& path, const std::string& hash_hex,
                                           std::string& error) {
  error.clear();
  if (path.empty()) {
    error = "文件路径为空";
    return false;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    error = "文件路径过长";
    return false;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes, error)) {
    return false;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return false;
  }

  struct trammel_ioctl_add_whitelist req {};
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());
  std::memcpy(req.hash, hash_bytes, TRAMMEL_HASH_LEN);

  int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_WHITELIST, &req);
  int saved_errno = errno;
  close(fd);
  if (rc != 0) {
    error = "调用 TRAMMEL_IOCTL_ADD_WHITELIST 失败: " + std::string(std::strerror(saved_errno));
    return false;
  }
  return true;
}

bool TrammelDeviceClient::AddProcWhitelist(int domain_id, const std::string& path,
                                           const std::string& hash_hex, std::string& error) {
  error.clear();
  if (domain_id <= 0) {
    error = "内核domain_id无效";
    return false;
  }
  if (path.empty()) {
    error = "应用白名单路径为空";
    return false;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    error = "应用白名单路径过长";
    return false;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes, error)) {
    return false;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return false;
  }

  struct trammel_ioctl_add_proc_whitelist req {};
  req.domain_id = static_cast<__s32>(domain_id);
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());
  std::memcpy(req.hash, hash_bytes, TRAMMEL_HASH_LEN);

  int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_PROC_WHITELIST, &req);
  int saved_errno = errno;
  close(fd);
  if (rc != 0) {
    error =
        "调用 TRAMMEL_IOCTL_ADD_PROC_WHITELIST 失败: " + std::string(std::strerror(saved_errno));
    return false;
  }
  return true;
}

RemoveProcWhitelistResult TrammelDeviceClient::RemoveProcWhitelist(int domain_id,
                                                                   const std::string& path,
                                                                   const std::string& hash_hex) {
  RemoveProcWhitelistResult result;
  if (domain_id <= 0) {
    result.error = "内核domain_id无效";
    return result;
  }
  if (path.empty()) {
    result.error = "应用白名单路径为空";
    return result;
  }
  if (path.size() >= TRAMMEL_PATH_MAX) {
    result.error = "应用白名单路径过长";
    return result;
  }

  unsigned char hash_bytes[TRAMMEL_HASH_LEN] = {0};
  if (!ParseSha256Hex(hash_hex, hash_bytes, result.error)) {
    return result;
  }

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    result.error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return result;
  }

  struct trammel_ioctl_remove_proc_whitelist req {};
  req.domain_id = static_cast<__s32>(domain_id);
  req.path_len = static_cast<__u32>(path.size());
  std::memcpy(req.path, path.data(), path.size());
  std::memcpy(req.hash, hash_bytes, TRAMMEL_HASH_LEN);

  int rc = ioctl(fd, TRAMMEL_IOCTL_REMOVE_PROC_WHITELIST, &req);
  int saved_errno = errno;
  close(fd);
  if (rc != 0) {
    if (saved_errno == EIO) {
      result.ok = true;
      result.already_absent = true;
      return result;
    }
    result.error =
        "调用 TRAMMEL_IOCTL_REMOVE_PROC_WHITELIST 失败: " + std::string(std::strerror(saved_errno));
    return result;
  }

  result.ok = true;
  return result;
}

bool TrammelDeviceClient::Unpin(std::string& error) {
  error.clear();

  int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
    return false;
  }

  int rc = ioctl(fd, TRAMMEL_IOCTL_UNPIN);
  int saved_errno = errno;
  close(fd);
  if (rc != 0) {
    error = "调用 TRAMMEL_IOCTL_UNPIN 失败: " + std::string(std::strerror(saved_errno));
    return false;
  }
  return true;
}

TrammelClient& GetTrammelClient() {
  static TrammelDeviceClient device_client;
  return test_override != nullptr ? *test_override : device_client;
}

void SetTrammelClientForTest(TrammelClient* client) { test_override = client; }

}  // namespace kernel
