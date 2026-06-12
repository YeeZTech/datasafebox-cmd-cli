#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#include "cli/auth_commands.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "cli/domain_commands.h"
#include "crypto/encrypt_utils.h"
#include "db/database.h"
#include "net/api_client.h"
#include "services/backend_labels.h"
#include "utils/export_audit_utils.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

using cli_support::PrintAccountArrearsBlock;
using cli_support::ResolveDisplayName;
using cli_support::ResolveDomain;
using services::ChooseCreator;
using services::DomainStatusFromBackend;
using services::HasMeaningfulText;
using services::InstanceStatusFromBackend;
using services::PayerFromPayType;

namespace domain_commands {
namespace {

class UpdateCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "update"; }
  const char* Summary() const override { return "更新安全域描述"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int UpdateCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string desc = options.GetOption("desc", options.GetOption("description", ""));
  std::string trimmed_desc = utils::Trim(desc);

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return 2;
  }
  if (trimmed_desc.empty()) {
    output::PrintError("安全域描述不能为空");
    return 2;
  }

  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(desc, 500, "安全域描述不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto domain = ResolveDomain(db, identifier, rc);
  if (!domain) {
    return rc;
  }

  auto detail = db.GetDomain(domain->domain_code);
  if (!detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  std::string current_user = auth_commands::GetCurrentUser();
  if (detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能更新安全域描述");
    return 4;
  }
  if (!EnsureDomainWritable(*detail, "更新安全域描述")) {
    return 7;
  }

  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string update_error;
    std::string token;
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/domain/update/remarks");
      return 1;
    }
    if (domain_code.empty()) {
      output::PrintError("domainCode为空，无法调用 /api/domain/update/remarks");
      return 1;
    }
    if (!api.UpdateDomainRemarks(token, domain_code, desc, &backend_result, &update_error)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      if (!backend_result.result_desc.empty()) {
        output::PrintError(backend_result.result_desc);
      } else if (!update_error.empty()) {
        output::PrintError(update_error);
      } else {
        output::PrintError("调用后端接口失败: 更新安全域描述");
      }
      return 1;
    }
  }

  if (!db.UpdateDomainStatusAndDescription(detail->domain_code, detail->status, desc)) {
    output::PrintError("更新安全域描述失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域描述更新成功");
  std::cout << "安全域: " << detail->name << std::endl;
  std::cout << "描述: " << desc << std::endl;

  return 0;
}

void UpdateCommand::PrintHelp() const {
  std::cout << "更新安全域描述 (dv domain update)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain update <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --desc <描述>         安全域描述 (必填，最多500字符)" << std::endl;
  std::cout << "  --description <描述>  --desc 的别名" << std::endl;
  std::cout << std::endl;
  std::cout << "注意: 仅安全域创建者可更新描述，且描述不能为空或纯空白。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain update \"研发数据域\" --desc \"更新后的描述\"" << std::endl;
  std::cout << "  dv domain update D17736000000000001 --description \"新的描述\"" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeUpdateCommand() {
  return std::make_unique<UpdateCommand>();
}

int Update(const CommandOptions& options) {
  return UpdateCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
