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

class WhitelistDetailCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "whitelist-detail"; }
  const char* Summary() const override { return "查看应用白名单申请详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int WhitelistDetailCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  return ShowApplyDetailCommon(options, 1);
}

void WhitelistDetailCommand::PrintHelp() const {
  std::cout << "查看应用白名单申请详情 (dv audit whitelist-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit whitelist-detail <申请编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit whitelist-detail A17736720770637258" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeWhitelistDetailCommand() {
  return std::make_unique<WhitelistDetailCommand>();
}

int WhitelistDetail(const CommandOptions& options) {
  return WhitelistDetailCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace audit_commands
