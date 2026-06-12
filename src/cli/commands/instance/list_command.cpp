#include <chrono>
#include <cstdlib>
#include <iostream>
#include <locale>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <vector>

#include <core/byte.h>
#include <crypto/stdeth.h>
#include <toolkit/terminus.h>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/instance_commands.h"
#include "cli/instance_whitelist_utils.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "kernel/trammel_client.h"
#include "net/api_client.h"
#include "net/sentry_client.h"
#include "services/audit_file_items.h"
#include "services/auto_submit_service.h"
#include "services/backend_labels.h"
#include "services/domain_key_service.h"
#include "services/instance_extra.h"
#include "services/instance_sync.h"
#include "storage/disk_provisioner.h"
#include "storage/luks_volume.h"
#include "utils/export_audit_utils.h"
#include "utils/json_helper.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::AggregateWhitelistApplyState;
using services::AggregateWhitelistApplyStatus;
using services::AutoSubmitSummary;
using services::BuildAclJson;
using services::ChooseApplicant;
using services::DomainKeyService;
using services::GetWhitelistAuditMainItem;
using services::InstanceStatusFromBackend;
using services::IsNullLiteral;
using services::ParseAclFiles;
using services::ParseTrammelDomainId;
using services::RefreshApplyAuditFromBackend;
using services::RefreshLocalInstanceForList;
using services::ResolveDeleteEffectiveStatus;
using services::SyncInstanceApplyAuditsForShow;
using services::WithForwardedSkey;
using services::WithTrammelDomainId;
using storage::InstanceMountState;

namespace instance_commands {
namespace {

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看实例列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string domain_id = options.GetOption("d", options.GetOption("domain", ""));
  std::string status_filter = options.GetOption("status", "");
  std::string format = options.format;

  // Convert status filter
  if (status_filter == "pending") {
    status_filter = "待审核";
  } else if (status_filter == "authorized") {
    status_filter = "已授权";
  } else if (status_filter == "running") {
    status_filter = "运行中";
  } else if (status_filter == "expired") {
    status_filter = "已结束";
  } else if (status_filter == "closed") {
    status_filter = "已关闭";
  } else if (status_filter == "rejected") {
    status_filter = "已拒绝";
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  auto current_user_info = db.GetUserByAuthUserId(current_user);

  auto& api = api_client::Client::Instance();
  std::string token = current_user_info ? current_user_info->token : "";

  std::string domain_code;
  if (!domain_id.empty()) {
    int rc = 0;
    auto domain = ResolveDomain(db, domain_id, rc);
    if (!domain) {
      return rc;
    }
    domain_code = domain->domain_code;
  }

  auto instances = db.GetDomainInstances(domain_code, status_filter);

  std::vector<DomainInstance> own_instances;
  for (const auto& inst : instances) {
    if (inst.creator != current_user) {
      continue;
    }
    own_instances.push_back(inst);
  }

  bool can_refresh_from_backend = api.Enabled() && !token.empty();
  if (!own_instances.empty() && !can_refresh_from_backend) {
    if (!api.Enabled()) {
      output::PrintWarning("后端接口未启用，dv instance list将使用本地实例缓存。");
    } else {
      output::PrintWarning("未获取到token，dv instance list将使用本地实例缓存。");
    }
  }

  std::vector<DomainInstance> filtered_instances;
  for (auto inst : own_instances) {
    bool removed = false;
    if (can_refresh_from_backend) {
      RefreshLocalInstanceForList(db, api, token, inst, removed);
    }
    if (removed) {
      continue;
    }

    if (inst.creator != current_user) {
      continue;
    }
    if (!domain_code.empty() && inst.domain_code != domain_code) {
      continue;
    }
    if (!status_filter.empty() && inst.status != status_filter) {
      continue;
    }

    filtered_instances.push_back(inst);
  }

  std::cout << std::endl;
  std::cout << "安全域实例列表 (共 " << filtered_instances.size() << " 个)" << std::endl;

  if (filtered_instances.empty()) {
    output::PrintInfo("暂无安全域实例。");
    return 0;
  }

  TablePrinter table;
  table.SetHeaders({"#", "安全域实例编号", "实例名称", "所属安全域", "状态", "创建时间"});

  int index = 1;
  for (const auto& inst : filtered_instances) {
    auto domain = db.FindDomainByIdentifier(inst.domain_code);
    std::string domain_name = domain ? domain->name : inst.domain_code;

    table.AddRow({std::to_string(index++), inst.instance_code, inst.name, domain_name, inst.status,
                  inst.created_at});
  }

  if (format == "json") {
    table.PrintJson();
  } else {
    table.Print();
  }

  return 0;
}

void ListCommand::PrintHelp() const {
  std::cout << "查看实例列表 (dv instance list)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance list [选项]" << std::endl;
  std::cout << "说明: 默认只展示当前账号创建的安全域实例" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -d, --domain <安全域>  筛选指定安全域" << std::endl;
  std::cout << "  --status <状态>        按状态筛选: running/closed/pending" << std::endl;
  std::cout << "  --format <格式>        输出格式: table/json" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance list" << std::endl;
  std::cout << "  dv instance list -d \"研发数据域\"" << std::endl;
  std::cout << "  dv instance list --status running" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

int List(const CommandOptions& options) {
  return ListCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
