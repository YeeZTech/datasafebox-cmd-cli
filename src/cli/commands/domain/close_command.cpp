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

class CloseCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "close"; }
  const char* Summary() const override { return "关闭安全域"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int CloseCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  bool force = options.force;

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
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

  // Check permission
  std::string current_user = auth_commands::GetCurrentUser();
  if (detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能关闭安全域");
    return 4;
  }

  if (detail->status == "已关闭") {
    output::PrintInfo("安全域 \"" + detail->name + "\" 已经是关闭状态。");
    return 0;
  }

  // Confirm
  if (!force) {
    std::cout << std::endl;
    if (!output::Confirm("确认关闭安全域 \"" + detail->name + "\"？", false)) {
      output::PrintInfo("操作已取消。");
      return 0;
    }
  }

  // Direct API call to /api/domain/disable
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string token;
    auto user_info = db.GetUserByAuthUserId(current_user);
    if (user_info) {
      token = user_info->token;
    }
    std::string domain_code =
        detail->domain_code.empty() ? domain->domain_code : detail->domain_code;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/domain/disable");
      return 1;
    }
    if (domain_code.empty()) {
      output::PrintError("domainCode为空，无法调用 /api/domain/disable");
      return 1;
    }
    if (!api.DisableDomain(token, domain_code, &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 关闭安全域");
      return 1;
    }
  }

  // Update domain status
  if (!db.UpdateDomainStatus(detail->domain_code, "已关闭")) {
    output::PrintError("关闭安全域失败");
    return 1;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域 \"" + detail->name + "\" 已关闭。");

  return 0;
}

void CloseCommand::PrintHelp() const {
  std::cout << "关闭安全域 (dv domain close)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain close <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --force  跳过确认提示" << std::endl;
  std::cout << std::endl;
  std::cout << "注意: 关闭安全域后，所有相关实例将被停止，加密文件将无法访问。" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain close \"研发数据域\"" << std::endl;
  std::cout << "  dv domain close \"研发数据域\" --force" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeCloseCommand() {
  return std::make_unique<CloseCommand>();
}

int Close(const CommandOptions& options) {
  return CloseCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
