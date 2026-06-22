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

class UpdateCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "update"; }
  const char* Summary() const override { return "更新安全域描述"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int UpdateCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string desc = options.GetOption("desc", options.GetOption("description", ""));

  if (identifier.empty()) {
    output::PrintError("请提供安全域名称、安全域编号或公钥");
    return cli_support::kUnknownActionErrorCode;
  }
  if (desc.empty()) {
    output::PrintError("安全域描述不能为空");
    return cli_support::kUnknownActionErrorCode;
  }
  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(desc, 500, "安全域描述不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto detail = cli_support::ResolveDomain(runtime, identifier, rc);
  if (!detail.has_value()) {
    return rc;
  }
  if (!EnsureCreator(runtime, *detail, "更新安全域描述")) {
    return cli_support::kPermissionErrorCode;
  }
  if (!EnsureDomainWritable(*detail, "更新安全域描述")) {
    return cli_support::kInvalidStateErrorCode;
  }

  const bridge::OpResult result = runtime.bridge.UpdateDomainDesc(detail->domain_code, ToQ(desc));
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  std::cout << std::endl;
  output::PrintSuccess("安全域描述更新成功");
  return 0;
}

void UpdateCommand::PrintHelp() const {
  std::cout << "更新安全域描述 (dv domain update)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain update <安全域名称|安全域编号|公钥> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --desc <描述>        安全域描述 (必填，最多500字符)" << std::endl;
  std::cout << "  --description <描述> --desc 的别名" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain update \"研发数据域\" --desc \"新的描述\"" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeUpdateCommand() {
  return std::make_unique<UpdateCommand>();
}

}  // namespace domain_commands
