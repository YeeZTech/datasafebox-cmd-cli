#ifndef DATASAFEBOX_CMD_CLI_SRC_SERVICES_INSTANCE_EXTRA_H_
#define DATASAFEBOX_CMD_CLI_SRC_SERVICES_INSTANCE_EXTRA_H_

#include <string>
#include <vector>

#include "net/api_client.h"

// Accessors for the JSON blobs stored on DomainInstance: `extra` (kernel domain id, forwarded
// domain key) and `acl` (apply file list). The JSON keys are part of the local persistence
// format and must not change.
namespace services {

int ParseTrammelDomainId(const std::string& extra);
std::string WithTrammelDomainId(const std::string& extra, int domain_id);
std::string WithForwardedSkey(const std::string& extra, const std::string& forwarded_skey);

std::string BuildAclJson(const std::vector<api_client::Client::ApplyFile>& files);
std::vector<api_client::Client::ApplyFile> ParseAclFiles(const std::string& acl_json);

}  // namespace services

#endif  // DATASAFEBOX_CMD_CLI_SRC_SERVICES_INSTANCE_EXTRA_H_
