#ifndef DATASAFEBOX_CMD_CLI_SRC_KERNEL_TRAMMEL_CLIENT_H_
#define DATASAFEBOX_CMD_CLI_SRC_KERNEL_TRAMMEL_CLIENT_H_

#include <string>

namespace kernel {

struct RemoveProcWhitelistResult {
  bool ok = false;
  bool already_absent = false;
  std::string error;
};

// Access interface for the trammel kernel module (/dev/trammel). Tests install a fake via
// SetTrammelClientForTest so command flows can run without the kernel module loaded.
class TrammelClient {
 public:
  virtual ~TrammelClient() = default;

  // Registers a domain mount path with the kernel; on success domain_id holds the kernel id.
  virtual bool AddDomain(const std::string& path, int& domain_id, std::string& error) = 0;
  virtual bool RemoveDomain(int domain_id, std::string& error) = 0;
  virtual bool AddFileWhitelist(const std::string& path, const std::string& hash_hex,
                                std::string& error) = 0;
  virtual bool AddProcWhitelist(int domain_id, const std::string& path, const std::string& hash_hex,
                                std::string& error) = 0;
  virtual RemoveProcWhitelistResult RemoveProcWhitelist(int domain_id, const std::string& path,
                                                        const std::string& hash_hex) = 0;
  virtual bool Unpin(std::string& error) = 0;
};

// Default implementation backed by ioctl calls on /dev/trammel.
class TrammelDeviceClient : public TrammelClient {
 public:
  bool AddDomain(const std::string& path, int& domain_id, std::string& error) override;
  bool RemoveDomain(int domain_id, std::string& error) override;
  bool AddFileWhitelist(const std::string& path, const std::string& hash_hex,
                        std::string& error) override;
  bool AddProcWhitelist(int domain_id, const std::string& path, const std::string& hash_hex,
                        std::string& error) override;
  RemoveProcWhitelistResult RemoveProcWhitelist(int domain_id, const std::string& path,
                                                const std::string& hash_hex) override;
  bool Unpin(std::string& error) override;
};

// Process-wide client used by command flows; returns the device client unless a test override is
// installed. Replaced by explicit injection once commands take their dependencies directly.
TrammelClient& GetTrammelClient();

// Installs a test override; pass nullptr to restore the device client.
void SetTrammelClientForTest(TrammelClient* client);

}  // namespace kernel

#endif  // DATASAFEBOX_CMD_CLI_SRC_KERNEL_TRAMMEL_CLIENT_H_
