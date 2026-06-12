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

class InstanceDetailCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "instance-detail"; }
  const char* Summary() const override { return "查看实例化申请详情"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int InstanceDetailCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string instance_code = options.GetPositionalArg(0);

  if (instance_code.empty()) {
    output::PrintError("请提供实例编号");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  auto instance = db.GetDomainInstance(instance_code);
  if (!instance) {
    output::PrintError("未找到实例: " + instance_code);
    return 5;
  }

  // Verify permission
  std::string current_user = auth_commands::GetCurrentUser();
  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail || domain_detail->creator != current_user) {
    output::PrintError("您没有权限查看此实例的审核详情");
    return 4;
  }

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    std::string token = current_user_info ? current_user_info->token : "";
    std::string hydrate_error;
    if (!HydrateInstanceFromBackendIfNeeded(db, api, token, *instance, true, current_user,
                                            hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }
  }

  std::cout << std::endl;
  std::cout << "安全域实例化申请详情" << std::endl;

  double storage_gb = static_cast<double>(instance->volume_size) / (1024.0 * 1024.0 * 1024.0);
  std::ostringstream storage_ss;
  storage_ss.setf(std::ios::fixed);
  storage_ss << std::setprecision(2) << storage_gb << " GB";

  std::vector<std::pair<std::string, std::string>> items = {
      {"实例编号", instance->instance_code},
      {"实例名称", instance->name},
      {"状态", instance->status},
      {"申请者", ResolveDisplayName(db, instance->creator)},
      {"存储空间", storage_ss.str()},
      {"申请时间", instance->created_at}};
  output::PrintDetailBox("申请详情", items);

  return 0;
}

void InstanceDetailCommand::PrintHelp() const {
  std::cout << "查看实例化申请详情 (dv audit instance-detail)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit instance-detail <实例编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit instance-detail I17726096359687372" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeInstanceDetailCommand() {
  return std::make_unique<InstanceDetailCommand>();
}

int InstanceDetail(const CommandOptions& options) {
  return InstanceDetailCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace audit_commands
