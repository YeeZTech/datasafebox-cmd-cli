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

class CreateCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "create"; }
  const char* Summary() const override { return "创建安全域"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int CreateCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string name = options.GetOption("n", options.GetOption("name"));
  std::string payer = options.GetOption("payer");
  std::string desc = options.GetOption("desc", options.GetOption("description", ""));
  std::string users = options.GetOption("users", "");

  if (name.empty()) {
    output::PrintError("请提供安全域名称 (-n 或 --name)");
    return 2;
  }
  if (payer.empty()) {
    output::PrintError("请提供费用承担方 (--payer): 创建者 或 使用者");
    return 2;
  }
  if (payer != "创建者" && payer != "使用者") {
    output::PrintError("费用承担方必须是“创建者”或“使用者” (--payer)");
    return 2;
  }

  std::string validation_error;
  if (!utils::ValidateDomainName(name, &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }
  if (!utils::ValidateMaxUtf8Length(desc, 500, "安全域描述不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return 2;
  }

  std::string current_user = auth_commands::GetCurrentUser();

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  if (db.DomainNameExists(name)) {
    output::PrintError("该名称已被使用，请尝试其他名称");
    return 6;
  }

  // Generate key pair using encrypt_utils
  auto key_pair = encrypt_utils::GenerateKeyPair();
  if (key_pair.public_key.empty() || key_pair.private_key.empty()) {
    output::PrintError("生成密钥对失败");
    return 1;
  }
  std::string pub_key = key_pair.public_key;
  std::string private_key = key_pair.private_key;

  std::string created_at = utils::GetCurrentTimestamp();

  // Create domain
  Domain domain;
  domain.name = name;
  domain.creator = current_user;
  domain.status = "运行中";
  domain.payer = payer;
  domain.description = desc;
  domain.public_key = pub_key;
  domain.created_at = created_at;
  domain.updated_at = created_at;

  auto& api = api_client::Client::Instance();
  if (!api.Enabled()) {
    output::PrintError("后端接口未启用，无法创建安全域");
    return 1;
  }

  std::string token;
  auto current_user_info = db.GetUserByAuthUserId(current_user);
  if (current_user_info) {
    token = current_user_info->token;
  }
  if (token.empty()) {
    output::PrintError("未获取到token，无法调用 /api/domain/create");
    return 1;
  }

  std::string encrypted_private_key;
  std::string openbao_error;
  if (!api.OpenBaoEncryptText(token, private_key, encrypted_private_key, openbao_error)) {
    output::PrintError("使用 OpenBao 加密安全域私钥失败: " + openbao_error);
    return 1;
  }
  domain.private_key = encrypted_private_key;

  // Parse visible users and enrich via local /api/user/searchUserByName
  if (!users.empty()) {
    auto user_list = utils::Split(users, ',');
    for (const auto& u : user_list) {
      VisibleUser vu;
      std::string resolve_error;
      if (!ResolveVisibleUserInput(db, api, token, u, vu, resolve_error)) {
        output::PrintError(resolve_error);
        return 1;
      }
      domain.visible_users.push_back(vu);
    }
  }

  auto create_result = api.CreateDomain(domain, domain.visible_users, token, encrypted_private_key);
  if (!create_result.ok) {
    if (PrintAccountArrearsBlock(create_result.backend_result)) {
      return 1;
    }
    std::string err = create_result.error.empty() ? "" : (": " + create_result.error);
    output::PrintError("调用后端接口失败: 创建安全域" + err);
    return 1;
  }
  if (create_result.domain_code.empty()) {
    output::PrintError("后端未返回domainCode，无法写入本地安全域");
    return 1;
  }
  domain.domain_code = create_result.domain_code;
  for (auto& vu : domain.visible_users) {
    vu.domain_code = domain.domain_code;
  }

  if (!db.AddDomain(domain)) {
    output::PrintError("创建安全域失败");
    return 1;
  }

  // Print success message
  std::cout << std::endl;
  output::PrintSuccess("安全域创建成功！");

  std::string display_domain_code = domain.domain_code.empty() ? pub_key : domain.domain_code;

  std::vector<std::pair<std::string, std::string>> items = {
      {"安全域编号", display_domain_code},
      {"名称", name},
      {"公钥", pub_key},
      {"创建者", ResolveDisplayName(db, current_user)},
      {"状态", "运行中"},
      {"费用承担方", utils::PayerToDisplay(payer)},
      {"创建时间", created_at},
      {"描述", desc.empty() ? "-" : desc}};

  if (!domain.visible_users.empty()) {
    std::string user_str;
    for (size_t i = 0; i < domain.visible_users.size(); ++i) {
      if (i > 0) {
        user_str += ", ";
      }
      user_str += ResolveDisplayName(db, domain.visible_users[i].auth_user_id);
    }
    items.push_back({"可见用户", user_str});
  }

  output::PrintDetailBox("安全域详情", items);

  return 0;
}

void CreateCommand::PrintHelp() const {
  std::cout << "创建安全域 (dv domain create)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain create [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -n, --name <名称>    安全域名称 (2~32字符，仅支持中文、英文、数字、_、-，必填)"
            << std::endl;
  std::cout << "  --payer <承担方>     费用承担方: 创建者/使用者 (必填)" << std::endl;
  std::cout << "  --desc <描述>        安全域描述 (可选，最多500字符)" << std::endl;
  std::cout << "  --users <用户列表>   可见用户，逗号分隔" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain create -n \"研发数据域\" --payer 创建者" << std::endl;
  std::cout << "  dv domain create -n \"财务数据域\" --payer 使用者 --desc "
               "\"财务敏感数据\" --users alice,bob"
            << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeCreateCommand() {
  return std::make_unique<CreateCommand>();
}

int Create(const CommandOptions& options) {
  return CreateCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
