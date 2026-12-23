#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <iostream>
#include <memory>
#include <optional>

#include "bridge/argv_whitelist_input.h"
#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/actions.h"
#include "cli/commands/instance/common.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"
#include "utils/utils.h"

namespace instance_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

struct RemovalCandidate {
  QString file_code;
  QString apply_code;
  QString file_path;
  dscc::ArgvWhitelistSpec argv_spec;
  QString fallback_display;
};

class RemoveWhitelistCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "remove-whitelist"; }
  const char* Summary() const override { return "移除应用白名单"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int RemoveWhitelistCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string identifier = options.GetPositionalArg(0);
  const std::string app_path = options.GetOption("p", options.GetOption("path"));
  const std::string file_code_opt = options.GetOption("file-code", "");
  const std::string apply_code_opt = options.GetOption("apply-code", "");

  if (identifier.empty()) {
    output::PrintError("请提供实例编号");
    return cli_support::kUnknownActionErrorCode;
  }
  if (app_path.empty() && file_code_opt.empty() && apply_code_opt.empty()) {
    output::PrintError(
        "请提供应用程序路径或名称 (-p 或 --path)，或指定 --file-code / --apply-code");
    return cli_support::kUnknownActionErrorCode;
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
  if (!EnsureInstanceRunning(*instance, "移除应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }
  // 和添加同一道关：移除要同步删掉内核条目，而内核域只在盘挂在本机时才存在。
  // 盘不在本机就放行，等于告诉用户已经移除，而本地内核条目原封不动。
  if (!EnsureInstanceLocallyAvailable(*instance, "移除应用白名单")) {
    return cli_support::kInvalidStateErrorCode;
  }

  // 查询该实例的白名单审核记录：只允许移除“已授权”的生效白名单，待审核/已拒绝
  // 记录不参与移除候选，避免与同命令行生效条目产生无法消歧的冲突。
  bridge::OpResult audit_status;
  const QList<dscc::AuditInfo> audits =
      runtime.bridge.ListAudits(instance->domain_code, bridge::kApplyTypeWhitelist, &audit_status);
  QHash<QString, dscc::AuditInfo> audit_by_file_code;
  QHash<QString, dscc::AuditInfo> master_by_apply_code;
  QHash<QString, QString> argv_display_by_apply_code;
  for (const dscc::AuditInfo& audit : audits) {
    if (audit.instance_code != instance->instance_code) {
      continue;
    }
    if (!audit.file_code.isEmpty()) {
      audit_by_file_code.insert(audit.file_code, audit);
    }
    if (!audit.apply_code.isEmpty()) {
      if (audit.is_master || !master_by_apply_code.contains(audit.apply_code)) {
        master_by_apply_code.insert(audit.apply_code, audit);
      }
      QString cmdline;
      int match_mode = 0;
      if (bridge::ParseArgvDisplay(audit.file_name, &cmdline, &match_mode)) {
        argv_display_by_apply_code.insert(audit.apply_code, cmdline);
      }
    }
  }

  const QString wanted_file_code = ToQ(file_code_opt).trimmed();
  const QString wanted_apply_code = ToQ(apply_code_opt).trimmed();

  // 若显式指定了 --file-code 或 --apply-code，且对应记录存在但并非“已授权”，
  // 直接给出状态原因而非笼统报“不在白名单中”。
  if (!wanted_file_code.isEmpty() && audit_by_file_code.contains(wanted_file_code)) {
    const dscc::AuditInfo& matched = audit_by_file_code.value(wanted_file_code);
    if (matched.status != bridge::kAuditStatusApproved) {
      output::PrintError(
          "白名单文件 "
          " + ToStd(wanted_file_code) + "
          " 当前状态为「" +
          ToStd(bridge::AuditStatusText(matched.status)) + "」，仅支持移除已授权的应用白名单");
      return cli_support::kInvalidStateErrorCode;
    }
  }
  if (!wanted_apply_code.isEmpty() && master_by_apply_code.contains(wanted_apply_code)) {
    const dscc::AuditInfo& matched = master_by_apply_code.value(wanted_apply_code);
    if (matched.status != bridge::kAuditStatusApproved) {
      output::PrintError(
          "白名单申请 "
          " + ToStd(wanted_apply_code) + "
          " 当前状态为「" +
          ToStd(bridge::AuditStatusText(matched.status)) + "」，仅支持移除已授权的应用白名单");
      return cli_support::kInvalidStateErrorCode;
    }
  }

  // 把应用路径/名称解析为后端 fileCode（取自本地 acl 申请文件，过滤掉非已授权条目）。
  // 兼容三种输入：规范化真实路径（命中新条目，如 /usr/bin/python3.8）、原始符号链接路径
  //（命中历史遗留条目，如 /usr/bin/python3）、以及应用名（如 python3.8）。
  const QString target = ToQ(app_path);
  const QString canonical_target =
      app_path.empty() ? QString() : ToQ(utils::CanonicalizePath(app_path));
  QString wanted_cmdline;
  if (options.HasTrailingArgs()) {
    dscc::ArgvWhitelistSpec wanted;
    for (const std::string& argument : options.trailing_args) {
      wanted.argv.push_back(ToQ(argument));
    }
    wanted_cmdline = bridge::FormatCommandLine(wanted);
  }

  QList<RemovalCandidate> candidates;
  QSet<QString> seen_file_codes;
  for (const dscc::InstanceApplyFileInfo& file : instance->instance_apply_files) {
    const QString fc = file.file_code.trimmed();
    QString apply_code;
    if (!fc.isEmpty() && audit_by_file_code.contains(fc)) {
      const dscc::AuditInfo& audit = audit_by_file_code.value(fc);
      if (audit.status != bridge::kAuditStatusApproved) {
        continue;
      }
      apply_code = audit.apply_code;
    } else if (audit_status.ok && !audits.isEmpty() && !fc.isEmpty()) {
      // 审核列表已成功返回但该 fileCode 不在有效审核记录中（例如已被撤销或清理），跳过。
      continue;
    }

    if (!wanted_file_code.isEmpty() && fc != wanted_file_code) {
      continue;
    }
    if (!wanted_apply_code.isEmpty() && apply_code != wanted_apply_code) {
      continue;
    }
    if (!app_path.empty() && file.file_path != canonical_target && file.file_path != target &&
        QFileInfo(file.file_path).fileName() != target) {
      continue;
    }
    if (!wanted_cmdline.isEmpty() && bridge::FormatCommandLine(file.argv_spec) != wanted_cmdline) {
      continue;
    }
    candidates.push_back(
        RemovalCandidate{fc, apply_code, file.file_path, file.argv_spec, QString()});
    if (!fc.isEmpty()) {
      seen_file_codes.insert(fc);
    }
  }

  // 若显式按 --file-code / --apply-code 指定，且本地 acl 未包含但审核库中存在已授权主记录
  // （例如跨端提交的条目），补充为候选以允许精准移除。
  if (candidates.isEmpty() && (!wanted_file_code.isEmpty() || !wanted_apply_code.isEmpty())) {
    std::optional<dscc::AuditInfo> fallback_audit;
    if (!wanted_file_code.isEmpty() && audit_by_file_code.contains(wanted_file_code)) {
      const dscc::AuditInfo& audit = audit_by_file_code.value(wanted_file_code);
      if (audit.status == bridge::kAuditStatusApproved &&
          (wanted_apply_code.isEmpty() || audit.apply_code == wanted_apply_code)) {
        fallback_audit = audit;
      }
    } else if (!wanted_apply_code.isEmpty() && master_by_apply_code.contains(wanted_apply_code)) {
      const dscc::AuditInfo& audit = master_by_apply_code.value(wanted_apply_code);
      if (audit.status == bridge::kAuditStatusApproved) {
        fallback_audit = audit;
      }
    }
    if (fallback_audit.has_value() && !seen_file_codes.contains(fallback_audit->file_code)) {
      const QString cmdline = argv_display_by_apply_code.value(fallback_audit->apply_code);
      const bool path_ok = app_path.empty() || fallback_audit->file_name == target ||
                           QFileInfo(fallback_audit->file_name).fileName() == target;
      const bool cmd_ok = wanted_cmdline.isEmpty() || cmdline == wanted_cmdline;
      if (path_ok && cmd_ok) {
        candidates.push_back(RemovalCandidate{fallback_audit->file_code, fallback_audit->apply_code,
                                              fallback_audit->file_name, dscc::ArgvWhitelistSpec(),
                                              cmdline});
      }
    }
  }

  if (candidates.isEmpty()) {
    if (!wanted_file_code.isEmpty()) {
      output::PrintError("未找到已授权的白名单文件编号: " + ToStd(wanted_file_code));
    } else if (!wanted_apply_code.isEmpty()) {
      output::PrintError("未找到已授权的白名单申请编号: " + ToStd(wanted_apply_code));
    } else {
      output::PrintError(wanted_cmdline.isEmpty()
                             ? ("应用 "
                                " + app_path + "
                                " 不在已授权的应用白名单中")
                             : ("该命令行不在已授权的应用白名单中: " + ToStd(wanted_cmdline)));
    }
    return cli_support::kNotFoundErrorCode;
  }
  if (candidates.size() > 1) {
    output::PrintError("匹配到 " + std::to_string(candidates.size()) +
                       " 条已授权白名单，请用 `--` 给出完整命令行，或使用 --file-code / "
                       "--apply-code 精准指定要移除的条目");
    TablePrinter table;
    table.SetHeaders({"#", "申请编号", "文件编号", "匹配模式", "命令行"});
    int index = 1;
    for (const RemovalCandidate& cand : candidates) {
      const std::string mode_text = cand.argv_spec.IsEmpty()
                                        ? "路径"
                                        : ToStd(bridge::MatchModeText(cand.argv_spec.match_mode));
      const std::string cmd_text =
          !cand.argv_spec.IsEmpty()
              ? ToStd(bridge::FormatCommandLine(cand.argv_spec))
              : (!cand.fallback_display.isEmpty() ? ToStd(cand.fallback_display)
                                                  : ("(按路径授权) " + ToStd(cand.file_path)));
      table.AddRow({std::to_string(index++),
                    cand.apply_code.isEmpty() ? "-" : ToStd(cand.apply_code),
                    cand.file_code.isEmpty() ? "-" : ToStd(cand.file_code), mode_text, cmd_text});
    }
    table.Print();
    return cli_support::kUnknownActionErrorCode;
  }

  const QString file_code = candidates.front().file_code;
  if (file_code.isEmpty()) {
    output::PrintError("该白名单条目还没有拿到后端文件编号，请稍后重试");
    return cli_support::kNotFoundErrorCode;
  }

  const bridge::OpResult result =
      runtime.bridge.RemoveWhitelistFromInstance(instance->instance_code, file_code);
  if (!result.ok) {
    output::PrintError(ToStd(result.error));
    return cli_support::kGeneralErrorCode;
  }

  const std::string target_label =
      !app_path.empty()
          ? app_path
          : (!wanted_file_code.isEmpty() ? ToStd(wanted_file_code) : ToStd(wanted_apply_code));
  output::PrintSuccess("已移除应用白名单: " + target_label);
  return 0;
}

void RemoveWhitelistCommand::PrintHelp() const {
  std::cout << "移除应用白名单 (dv instance remove-whitelist)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance remove-whitelist <实例编号> -p <应用路径或名称>" << std::endl;
  std::cout << "      dv instance remove-whitelist <实例编号> -p <应用路径> -- <程序> [参数...]"
            << std::endl;
  std::cout << "      dv instance remove-whitelist <实例编号> --file-code <文件编号>" << std::endl;
  std::cout << "      dv instance remove-whitelist <实例编号> --apply-code <申请编号>" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -p, --path <路径>       要移除的应用程序路径或名称" << std::endl;
  std::cout << "  --file-code <文件编号>  按主文件编号精准移除已授权白名单" << std::endl;
  std::cout << "  --apply-code <申请编号> 按申请编号精准移除已授权白名单" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 仅针对已授权生效的应用白名单，并同步移除内核条目（需实例处于运行中）。"
            << std::endl;
  std::cout << "      同一个程序可以有多条按命令行授权的白名单；此时可用 `--` 给出完整命令行，"
            << std::endl;
  std::cout << "      或直接用 --file-code / --apply-code 精准消歧。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeRemoveWhitelistCommand() {
  return std::make_unique<RemoveWhitelistCommand>();
}

}  // namespace instance_commands
