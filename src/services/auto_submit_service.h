#ifndef DATASAFEBOX_CMD_CLI_SRC_SERVICES_AUTO_SUBMIT_SERVICE_H_
#define DATASAFEBOX_CMD_CLI_SRC_SERVICES_AUTO_SUBMIT_SERVICE_H_

#include <string>
#include <vector>

#include "db/database.h"
#include "net/api_client.h"

namespace services {

struct AutoSubmitResultEntry {
  std::string apply_type_label;
  std::string apply_code;
  std::string file_code;
  std::string name;
  std::string path;
  std::string apply_time;
  std::string failure_reason;
};

struct AutoSubmitSummary {
  std::vector<AutoSubmitResultEntry> success_entries;
  std::vector<AutoSubmitResultEntry> failure_entries;

  bool HasAttempts() const { return !success_entries.empty() || !failure_entries.empty(); }
};

struct ApplyAutoSubmitTarget {
  int apply_type = 0;
  std::string domain_code;
  std::string instance_code;
  std::string apply_code;
  std::string file_code;
  std::string apply_time;
};

void PrintAutoSubmitSummary(const AutoSubmitSummary& summary);

// Submits approved whitelist/export applies to the trammel kernel module on behalf of the user:
// verifies the approval signature against the domain public key, performs the kernel ioctl, and
// records the submission in the local cache. Results are collected into AutoSubmitSummary for
// display; failures never abort the calling flow.
class AutoSubmitService {
 public:
  AutoSubmitService(Database& db, api_client::Client& api) : db_(db), api_(api) {}

  // Auto-submits eligible whitelist applies while showing an instance.
  void SubmitWhitelistAuditsForShow(const DomainInstance& instance, const Domain* domain,
                                    std::vector<Audit>& audits, AutoSubmitSummary& summary);

  // Auto-submits eligible export applies while showing an instance.
  void SubmitExportAuditsForShow(const Domain* domain, std::vector<Audit>& audits,
                                 AutoSubmitSummary& summary);

  // Auto-submits the apply referenced by a backend message (message list/read flows).
  bool SubmitApplyTarget(const std::string& token, const std::string& current_user,
                         const ApplyAutoSubmitTarget& target, AutoSubmitSummary& summary);

 private:
  Database& db_;
  api_client::Client& api_;
};

}  // namespace services

#endif  // DATASAFEBOX_CMD_CLI_SRC_SERVICES_AUTO_SUBMIT_SERVICE_H_
