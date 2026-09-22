#include <QFileInfo>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "bridge/argv_whitelist_input.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "utils/expire_date.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace instance_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

class AddWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "add-whitelist"; }
  const char* Summary() const override { return "添加应用白名单"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

// --arg-file 3 / --arg-file 1,3 / 重复给出都接受；返回 false 表示写法不合法。
bool ParseIndexList(const std::string& raw, std::vector<int>* out, std::string* error) {
  if (raw.empty() || raw == "true") {
    return true;
  }
  size_t begin = 0;
  while (begin <= raw.size()) {
    const size_t end = raw.find(',', begin);
    const std::string token =
        raw.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    if (!token.empty()) {
      try {
        size_t consumed = 0;
        const int index = std::stoi(token, &consumed);
        if (consumed != token.size() || index < 0) {
          *error = "参数下标必须是非负整数: " + token;
          return false;
        }
        out->push_back(index);
      } catch (const std::exception&) {
        *error = "参数下标必须是非负整数: " + token;
        return false;
      }
    }
    if (end == std::string::npos) {
      break;
    }
    begin = end + 1;
  }
  return true;
}

void PrintSpecSummary(const bridge::ArgvWhitelistParse& parse) {
  output::PrintInfo("可执行文件: " + parse.exec_path);
  output::PrintInfo("命令行: " + ToStd(bridge::FormatCommandLine(parse.spec)));
  output::PrintInfo(parse.spec.match_mode == dscc::ArgvWhitelistSpec::kMatchPrefix
                        ? "匹配模式: 前缀（允许进程追加运行参数）"
                        : "匹配模式: 全等（命令行必须逐项一致）");
  if (parse.spec.arg_file_indexes.isEmpty()) {
    output::PrintInfo("按内容锁定的参数: 无");
  } else {
    TablePrinter table;
    table.SetHeaders({"下标", "参数", "来源"});
    for (const int index : parse.spec.arg_file_indexes) {
      table.AddRow({std::to_string(index), ToStd(parse.spec.argv.at(index)),
                    parse.auto_detected_file_indexes.contains(index) ? "自动识别" : "--arg-file"});
    }
    output::PrintSectionHeader("按内容锁定的参数");
    table.Print();
  }
}

int AddWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string app_path = options.GetOption("p", options.GetOption("path"));
  const std::string reason = options.GetOption("reason", "");
  const std::string expire_date_option = options.GetOption("expire-date", "");

  if (identifier.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (app_path.empty() && !options.HasTrailingArgs()) {
    output::PrintError(
        "请提供应用程序路径 (-p 或 --path)，或在 `--` 之后给出完整命令行，"
        "如 -- /usr/bin/python3 /opt/infer.py");
    return cli_support::kUnknownActionErrorCode;
  }
  std::string validation_error;
  if (!utils::ValidateMaxUtf8Length(reason, 500, "申请原因不能超过500个字符", &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }
  if (!options.GetOption("ttl", "").empty()) {
    output::PrintError("--ttl 已废弃，请改用 --expire-date <日期>，如 --expire-date 2026-07-30");
    return cli_support::kUnknownActionErrorCode;
  }
  int64_t expire_date_ms = 0;
  if (!utils::ParseExpireDateToMs(expire_date_option, &expire_date_ms, &validation_error)) {
    output::PrintError(validation_error);
    return cli_support::kUnknownActionErrorCode;
  }

  // 两种粒度：`--` 之后给了命令行就按命令行授权（细粒度），否则沿用只按可执行
  // 文件路径授权的老语义。后者对解释器来说范围过宽——批了 python3 就等于批了它
  // 能跑的任何脚本——但既有部署依赖它，保持不变。
  dscc::ArgvWhitelistSpec argv_spec;
  std::string canonical_app_path;
  if (options.HasTrailingArgs()) {
    bridge::ArgvWhitelistInput input;
    input.argv = options.trailing_args;
    input.allow_extra_args = !options.GetOption("allow-extra-args", "").empty();
    input.exec_path_override = app_path;
    if (!ParseIndexList(options.GetOption("arg-file", ""), &input.file_indexes,
                        &validation_error) ||
        !ParseIndexList(options.GetOption("no-arg-file", ""), &input.no_file_indexes,
                        &validation_error)) {
      output::PrintError(validation_error);
      return cli_support::kUnknownActionErrorCode;
    }

    const bridge::ArgvWhitelistParse parse = bridge::BuildArgvWhitelistSpec(input);
    if (!parse.ok) {
      output::PrintError(parse.error);
      return cli_support::kUnknownActionErrorCode;
    }
    argv_spec = parse.spec;
    canonical_app_path = parse.exec_path;
    PrintSpecSummary(parse);
    for (const int index : parse.relative_path_indexes) {
      // 没能锁定的话授权就比用户以为的宽，必须说出来，而不是默默放过。
      output::PrintWarning("第 " + std::to_string(index) + " 个参数 \"" +
                           ToStd(argv_spec.argv.at(index)) +
                           "\" 是个已存在的文件，但写的是相对路径，因此**未**按内容锁定。"
                           "内核侧没有调用方的工作目录，解析不了相对路径；"
                           "改成绝对路径并以同样的写法启动程序，才能把它的内容一并纳入授权。");
    }
  } else {
    // 规范化可执行文件路径：解开符号链接（如 /usr/bin/python3 -> /usr/bin/python3.8），
    // 使提交/审批/内核白名单里的路径与内核运行时 d_path(exe_file) 一致，否则符号链接程序
    // 会因 strcmp 不等而不被识别为白名单免疫进程。
    canonical_app_path = utils::CanonicalizePath(app_path);
    const QFileInfo app_info(ToQ(canonical_app_path));
    if (!app_info.exists() || !app_info.isFile()) {
      output::PrintError("应用程序不存在或不是普通文件: " + canonical_app_path);
      return cli_support::kUnknownActionErrorCode;
    }
  }

  cli_support::CommandRuntime runtime(ctx);
  int runtime_rc = cli_support::PrepareRuntime(&runtime);
  if (runtime_rc != 0) {
    return runtime_rc;
  }

  int rc = 0;
  const auto instance = ResolveInstance(runtime, identifier, rc);
  if (!instance.has_value()) {
    return rc;
  }
  if (!EnsureInstanceCreator(runtime, *instance, "修改应用白名单")) {
    return cli_support::kPermissionErrorCode;
  }
  if (!EnsureInstanceRunning(*instance, "添加应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }
  // 白名单最终要落到该实例的内核域上，而内核域是挂载时才建立的。盘不在本机时
  // 提交只会往后端记一条永远进不了内核的申请，用户却以为已经生效。
  if (!EnsureInstanceLocallyAvailable(*instance, "添加应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }

  const bridge::OpResult result = runtime.bridge.AddWhitelistToInstance(
      instance->instance_code, ToQ(canonical_app_path), expire_date_ms, argv_spec, ToQ(reason));
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  if (argv_spec.IsEmpty()) {
    output::PrintSuccess("已提交应用白名单申请: " + canonical_app_path);
    if (canonical_app_path != app_path) {
      output::PrintInfo("已将 \"" + app_path + "\" 解析为真实程序路径: " + canonical_app_path);
    }
  } else {
    output::PrintSuccess("已提交应用白名单申请: " + ToStd(bridge::FormatCommandLine(argv_spec)));
    output::PrintInfo(
        "审核人会看到这一整条命令行并对它签名；改动命令行或被锁定文件的内容之后，"
        "都需要重新申请。");
  }
  output::PrintInfo("授权期限: " + utils::FormatExpireDate(expire_date_ms));
  output::PrintInfo("申请需等待安全域创建者审核。");
  return 0;
}

void AddWhitelistCommand::PrintHelp() const {
  std::cout << "添加应用白名单 (dv instance add-whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance add-whitelist <实例编号> -p <应用路径> "
               "[--expire-date <日期>] [--reason <原因>]"
            << std::endl;
  std::cout << "      dv instance add-whitelist <实例编号> [选项] -- <程序> [参数...]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -p, --path <路径>     应用程序主程序路径 (自动解析动态依赖)。" << std::endl;
  std::cout << "                        与 `--` 同时给出时，它作为真实可执行文件路径，"
            << std::endl;
  std::cout << "                        `--` 之后的第一项作为 argv[0]" << std::endl;
  std::cout << "  --expire-date <日期>  授权截止日期，不填为永久。支持 2026-07-30 与" << std::endl;
  std::cout << "                        2026/07/30 两种写法，当日 23:59:59 (UTC+8) 前有效"
            << std::endl;
  std::cout << "  --reason <原因>       申请原因 (最多500字符)" << std::endl;
  std::cout << "  --allow-extra-args    允许进程在授权的命令行之后追加参数 (前缀匹配)" << std::endl;
  std::cout << "  --arg-file <下标>     把该参数按文件内容锁定 (可写 1,3；必须是绝对路径)"
            << std::endl;
  std::cout << "  --no-arg-file <下标>  取消对该参数的自动内容锁定" << std::endl;
  std::cout << std::endl;
  std::cout << "细粒度授权:" << std::endl;
  std::cout << "  只按可执行文件授权对解释器来说不成其为身份——批了 /usr/bin/python3，" << std::endl;
  std::cout << "  就等于批了它能跑的任何脚本。`--` 之后给出完整命令行，授权即被收紧到" << std::endl;
  std::cout << "  这一条命令行；其中凡是绝对路径且确实存在的参数，会自动按内容哈希锁定。"
            << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance add-whitelist I1 -- /usr/bin/python3 /opt/infer.py --batch 8"
            << std::endl;
  std::cout << "  dv instance add-whitelist I1 --allow-extra-args -- /usr/bin/python3 /opt/infer.py"
            << std::endl;
  std::cout << "  dv instance add-whitelist I1 -- /usr/bin/java -jar /opt/app.jar" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 日期一律按 UTC+8 解释，与本机时区无关（与后端存储时区一致）。" << std::endl;
  std::cout << "      是否到期由服务端时钟裁决，修改本机时间或重启都不会延长。" << std::endl;
  std::cout << "      命中 LD_PRELOAD / PYTHONPATH 等注入类环境变量的进程，内核一律不授予"
            << std::endl;
  std::cout << "      豁免，无论命令行是否匹配。" << std::endl;
  std::cout << "      进程必须在白名单生效之后启动，更早启动的进程不会被识别。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeAddWhitelistCommand() {
  return std::make_unique<AddWhitelistCommand>();
}

}  // namespace instance_commands
