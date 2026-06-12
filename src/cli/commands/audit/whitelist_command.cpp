#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

#include <core/byte.h>

#include "cli/audit_commands.h"
#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/audit/actions.h"
#include "cli/commands/audit/common.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "services/domain_key_service.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using services::AggregateWhitelistApplyState;
using services::AggregateWhitelistApplyStatus;
using services::ChooseApplicant;
using services::ChooseCreator;
using services::DisplayNullableText;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::IsNullLiteral;

namespace audit_commands {
namespace {

class AuditWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "whitelist"; }
  const char* Summary() const override { return "审核应用白名单申请"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AuditWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  return AuditApplyCommon(options, 1);
}

void AuditWhitelistCommand::PrintHelp() const {
  std::cout << "审核应用白名单申请 (dv audit whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit whitelist <申请编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit whitelist A17736720770637258 --action approve" << std::endl;
  std::cout << "  dv audit whitelist A17736720770637258 --action reject" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeAuditWhitelistCommand() {
  return std::make_unique<AuditWhitelistCommand>();
}

int AuditWhitelist(const CommandOptions& options) {
  return AuditWhitelistCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace audit_commands
