#include <iostream>
#include <memory>

#include "bridge/dscc_bridge.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/domain/actions.h"
#include "cli/commands/domain/common.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace domain_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

class CreateCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "create"; }
  const char* Summary() const override { return "创建安全域"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int CreateCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string name = options.GetOption("n", options.GetOption("name"));
  const std::string payer = options.GetOption("payer");
  const std::string desc = options.GetOption("desc", options.GetOption("description", ""));
  const std::string users = options.GetOption("users", "");

  if (name.empty()) {
    output::PrintError("请提供安全域名称 (-n 或 --name)");
    return cli_support::kUnknownActionErrorCode;
  }
  if (payer.empty()) {
    output::PrintError("请提供费用承担方 (--payer): 创建者 或 使用者");
    return cli_support::kUnknownActionErrorCode;
  }
  if (payer != "创建者" && payer != "使用者") {
    output::PrintError("费用承担方必须是“创建者”或“使用者” (--payer)");
    return cli_support::kUnknownActionErrorCode;
  }

  std::string validation_error;
  if (!utils::ValidateDomainName(name, &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }
  if (!utils::ValidateMaxUtf8Length(desc, 500, "安全域描述不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  const QList<dscc::DomainInfo> domains = runtime.bridge.ListDomains();
  for (const dscc::DomainInfo& domain : domains) {
    if (domain.domain_name == ToQ(name)) {
      output::PrintError("该名称已被使用，请尝试其他名称");
      return 6;
    }
  }

  dscc::DomainInfo info;
  info.domain_name = ToQ(name).trimmed();
  info.remarks = ToQ(desc).trimmed();
  info.pay_type = (payer == "使用者") ? 2 : 1;
  const QString creator_display =
      !runtime.session.user_name.isEmpty() ? runtime.session.user_name : runtime.session.user_id;
  info.creator_user_id = runtime.session.user_id;
  info.creator_user_name = creator_display;
  info.creator_display_name = creator_display;

  if (!users.empty()) {
    for (const std::string& account : utils::Split(users, ',')) {
      dscc::VisibleUserInfo user;
      std::string resolve_error;
      if (!ResolveVisibleUserInput(runtime, utils::Trim(account), &user, &resolve_error)) {
        output::PrintError(resolve_error);
        return cli_support::kGeneralErrorCode;
      }
      info.visible_users.append(user);
    }
  }

  QString domain_code;
  const bridge::OpResult result = runtime.bridge.CreateDomain(info, &domain_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域创建成功！");

  const auto detail = runtime.bridge.DetailDomain(domain_code);
  std::vector<std::pair<std::string, std::string>> items = {
      {"安全域编号", ToStd(domain_code)},
      {"名称", name},
      {"公钥", detail.has_value() ? ToStd(detail->domain_pub_key) : "-"},
      {"创建者", ToStd(creator_display)},
      {"状态", "运行中"},
      {"费用承担方", payer},
      {"创建时间", detail.has_value() ? ToStd(bridge::FormatTimestamp(detail->created_at)) : "-"},
      {"描述", desc.empty() ? "-" : desc}};

  if (!info.visible_users.isEmpty()) {
    std::string user_str;
    for (int i = 0; i < info.visible_users.size(); ++i) {
      if (i > 0) {
        user_str += ", ";
      }
      user_str += ToStd(info.visible_users[i].auth_user_name);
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

}  // namespace domain_commands
