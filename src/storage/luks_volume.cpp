#include "storage/luks_volume.h"

#include <cstring>
#include <memory>

#include <libcryptsetup.h>

namespace storage {
namespace {

struct CryptDeviceDeleter {
  void operator()(struct crypt_device* cd) const { crypt_free(cd); }
};
using CryptDevicePtr = std::unique_ptr<struct crypt_device, CryptDeviceDeleter>;

void CollectCryptErrorLog(int level, const char* msg, void* usrptr) {
  if (level != CRYPT_LOG_ERROR || msg == nullptr || usrptr == nullptr) {
    return;
  }
  auto* sink = static_cast<std::string*>(usrptr);
  std::string line(msg);
  while (!line.empty() && line.back() == '\n') {
    line.pop_back();
  }
  if (line.empty()) {
    return;
  }
  if (!sink->empty()) {
    sink->append("; ");
  }
  sink->append(line);
}

std::string DescribeCryptFailure(const std::string& operation, int code, const std::string& log) {
  std::string message = operation + " 失败，返回码 " + std::to_string(code);
  if (code < 0) {
    message += " (" + std::string(std::strerror(-code)) + ")";
  }
  if (!log.empty()) {
    message += "，输出: " + log;
  }
  return message;
}

}  // namespace

std::string LuksMapperNameForInstance(const std::string& instance_code) {
  return "dv-" + instance_code;
}

std::string LuksMapperPathForInstance(const std::string& instance_code) {
  return "/dev/mapper/" + LuksMapperNameForInstance(instance_code);
}

bool IsLuksDevice(const std::string& device_path) {
  struct crypt_device* raw = nullptr;
  if (crypt_init(&raw, device_path.c_str()) < 0) {
    return false;
  }
  CryptDevicePtr device(raw);
  return crypt_load(device.get(), CRYPT_LUKS, nullptr) == 0;
}

bool LuksFormatDevice(const std::string& device_path, const std::string& passphrase,
                      std::string& error) {
  error.clear();
  struct crypt_device* raw = nullptr;
  int code = crypt_init(&raw, device_path.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("打开设备 " + device_path, code, "");
    return false;
  }
  CryptDevicePtr device(raw);
  std::string crypt_log;
  crypt_set_log_callback(device.get(), CollectCryptErrorLog, &crypt_log);
  // Same defaults as `cryptsetup luksFormat` 2.x: LUKS2, aes-xts-plain64, 512-bit volume key.
  code =
      crypt_format(device.get(), CRYPT_LUKS2, "aes", "xts-plain64", nullptr, nullptr, 64, nullptr);
  if (code < 0) {
    error = DescribeCryptFailure("LUKS 格式化", code, crypt_log);
    return false;
  }
  code = crypt_keyslot_add_by_volume_key(device.get(), CRYPT_ANY_SLOT, nullptr, 0,
                                         passphrase.data(), passphrase.size());
  if (code < 0) {
    error = DescribeCryptFailure("写入 LUKS 密钥槽", code, crypt_log);
    return false;
  }
  return true;
}

bool LuksOpenDevice(const std::string& device_path, const std::string& mapper_name,
                    const std::string& passphrase, std::string& error) {
  error.clear();
  struct crypt_device* raw = nullptr;
  int code = crypt_init(&raw, device_path.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("打开设备 " + device_path, code, "");
    return false;
  }
  CryptDevicePtr device(raw);
  std::string crypt_log;
  crypt_set_log_callback(device.get(), CollectCryptErrorLog, &crypt_log);
  code = crypt_load(device.get(), CRYPT_LUKS, nullptr);
  if (code < 0) {
    error = DescribeCryptFailure("读取 LUKS 头", code, crypt_log);
    return false;
  }
  code = crypt_activate_by_passphrase(device.get(), mapper_name.c_str(), CRYPT_ANY_SLOT,
                                      passphrase.data(), passphrase.size(), 0);
  if (code < 0) {
    error = DescribeCryptFailure("解锁 LUKS 设备", code, crypt_log);
    return false;
  }
  return true;
}

bool LuksCloseMapping(const std::string& mapper_name, std::string& error) {
  error.clear();
  struct crypt_device* raw = nullptr;
  int code = crypt_init_by_name(&raw, mapper_name.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("查找加密映射 " + mapper_name, code, "");
    return false;
  }
  CryptDevicePtr device(raw);
  std::string crypt_log;
  crypt_set_log_callback(device.get(), CollectCryptErrorLog, &crypt_log);
  code = crypt_deactivate(device.get(), mapper_name.c_str());
  if (code < 0) {
    error = DescribeCryptFailure("关闭加密映射", code, crypt_log);
    return false;
  }
  return true;
}

}  // namespace storage
