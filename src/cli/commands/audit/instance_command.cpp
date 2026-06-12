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

class AuditInstanceCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "instance"; }
  const char* Summary() const override { return "审核实例化申请"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int AuditInstanceCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string instance_id = options.GetPositionalArg(0);
  std::string action = options.GetOption("action");

  if (instance_id.empty()) {
    output::PrintError("请提供实例编号");
    return 2;
  }
  if (action.empty()) {
    output::PrintError("请提供审核操作 (--action): approve 或 reject");
    return 2;
  }
  if (action != "approve" && action != "reject") {
    output::PrintError("审核操作必须是 'approve' 或 'reject'");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  auto instance = db.GetDomainInstance(instance_id);
  if (!instance) {
    output::PrintError("未找到实例: " + instance_id);
    return 5;
  }

  if (instance->status != "待审核") {
    output::PrintError("实例 \"" + instance->name + "\" 状态为 \"" + instance->status +
                       "\"，无法审核");
    return 7;
  }

  // Verify permission
  std::string current_user = auth_commands::GetCurrentUser();
  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail || domain_detail->creator != current_user) {
    output::PrintError("只有安全域创建者才能审核实例化申请");
    return 4;
  }
  if (!EnsureDomainNotClosedForAudit(*domain_detail, "审核实例化申请")) {
    return 7;
  }

  std::string new_status = (action == "approve") ? "已授权" : "已拒绝";

  // Direct API call
  auto& api = api_client::Client::Instance();
  if (api.Enabled()) {
    api_client::Client::BackendResultMeta backend_result;
    std::string token;
    auto current_user_info = db.GetUserByAuthUserId(current_user);
    if (current_user_info) {
      token = current_user_info->token;
    }
    std::string instance_code = instance->instance_code;
    int is_approved = (action == "approve") ? 1 : 2;
    if (token.empty()) {
      output::PrintError("未获取到token，无法调用 /api/instance/approve");
      return 1;
    }
    std::string hydrate_error;
    if (!HydrateInstanceFromBackendIfNeeded(db, api, token, *instance, false, current_user,
                                            hydrate_error)) {
      output::PrintError(hydrate_error);
      return 1;
    }

    std::string encrypted_domain_pri_key;
    if (action == "approve") {
      if (!domain_detail) {
        output::PrintError("读取安全域信息失败");
        return 1;
      }

      std::string auth_user_id;
      std::string resolve_error;
      if (!ResolveDomainCreatorAuthUserId(*domain_detail, auth_user_id, resolve_error)) {
        output::PrintError("查询安全域创建者失败: " + resolve_error);
        return 1;
      }

      std::string domain_private_key_hex;
      std::string decrypt_error;
      if (!services::DomainKeyService(db, api).ResolveStoredDomainPrivateKeyHex(
              token, *domain_detail, domain_private_key_hex, decrypt_error)) {
        output::PrintError("解密安全域私钥失败: " + decrypt_error);
        return 1;
      }

      std::string encrypt_error;
      try {
        auto b_skey =
            ycrypto::hex_bytes(domain_private_key_hex.c_str(), domain_private_key_hex.size())
                .as<ycrypto::bytes>();
        if (!encrypt_utils::EncryptTextForAuthUserId(
                std::string(reinterpret_cast<const char*>(b_skey.data()), b_skey.size()),
                auth_user_id, encrypted_domain_pri_key, encrypt_error)) {
          output::PrintError("加密安全域私钥失败: " + encrypt_error);
          return 1;
        }
      } catch (const std::exception& e) {
        output::PrintError("解析安全域私钥失败: " + std::string(e.what()));
        return 1;
      }
    }

    if (!api.ApproveInstance(token, instance_code, is_approved, encrypted_domain_pri_key,
                             &backend_result)) {
      if (PrintAccountArrearsBlock(backend_result)) {
        return 1;
      }
      output::PrintError("调用后端接口失败: 审核实例");
      return 1;
    }
  }

  if (!db.UpdateInstanceStatusByCode(instance->instance_code, new_status)) {
    output::PrintError("审核操作失败");
    return 1;
  }

  std::cout << std::endl;
  if (action == "approve") {
    output::PrintSuccess("实例化申请已通过！");
    std::cout << std::endl;
    std::cout << "实例 \"" << instance->name << "\" 状态已更新为: 已授权" << std::endl;
    std::cout << "申请者 \"" << ResolveDisplayName(db, instance->creator)
              << "\" 现在可以启动该实例。" << std::endl;
  } else {
    output::PrintSuccess("实例化申请已拒绝。");
    std::cout << std::endl;
    std::cout << "实例 \"" << instance->name << "\" 状态已更新为: 已拒绝" << std::endl;
  }

  return 0;
}

void AuditInstanceCommand::PrintHelp() const {
  std::cout << "审核实例化申请 (dv audit instance)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv audit instance <实例编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv audit instance inst_12345 --action approve" << std::endl;
  std::cout << "  dv audit instance inst_12345 --action reject" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeAuditInstanceCommand() {
  return std::make_unique<AuditInstanceCommand>();
}

int AuditInstance(const CommandOptions& options) {
  return AuditInstanceCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace audit_commands
