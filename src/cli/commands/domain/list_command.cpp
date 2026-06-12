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

class ListCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "list"; }
  const char* Summary() const override { return "查看安全域列表"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ListCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string status_filter = options.GetOption("status", "");
  std::string format = options.format;

  // Convert status filter
  if (status_filter == "running") {
    status_filter = "运行中";
  } else if (status_filter == "closed") {
    status_filter = "已关闭";
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  std::string current_user = auth_commands::GetCurrentUser();

  // Pull remote domain list. Existing local domains are matched by domain_code
  // and only fields returned by /api/domain/list are refreshed here.
  auto& api = api_client::Client::Instance();
  bool has_remote_accessible_set = false;
  std::set<std::string> remote_accessible_domain_codes;
  if (api.Enabled()) {
    std::string token;
    auto user_info = db.GetUserByAuthUserId(current_user);
    if (user_info) {
      token = user_info->token;
    }
    if (!token.empty()) {
      bool all_remote_list_calls_ok = true;
      bool has_any_remote_list = false;
      std::set<std::string> synced_domain_codes;
      for (int creator_type : {1, 2}) {
        auto list_result = api.ListDomains(token, 1, -1, creator_type);
        if (!list_result.ok) {
          all_remote_list_calls_ok = false;
          continue;
        }
        has_any_remote_list = true;
        if (list_result.domains.empty()) {
          continue;
        }
        for (const auto& remote : list_result.domains) {
          if (remote.domain_code.empty() || remote.domain_public_key.empty()) {
            continue;
          }
          remote_accessible_domain_codes.insert(remote.domain_code);
          if (!synced_domain_codes.insert(remote.domain_code).second) {
            continue;
          }

          Domain domain;
          if (!remote.domain_code.empty()) {
            auto existing_detail = db.GetDomain(remote.domain_code);
            if (existing_detail) {
              domain = *existing_detail;
            }
          }

          if (domain.domain_code.empty()) {
            domain.domain_code = remote.domain_code;
          }
          if (!remote.domain_name.empty()) {
            domain.name = remote.domain_name;
          }
          if (!remote.domain_public_key.empty()) {
            domain.public_key = remote.domain_public_key;
          }
          if (creator_type == 1 && !remote.domain_private_key.empty()) {
            domain.private_key = remote.domain_private_key;
          }
          domain.status = DomainStatusFromBackend(remote.domain_status);
          if (domain.created_at.empty()) {
            domain.created_at = utils::GetCurrentTimestamp();
          }
          domain.updated_at = utils::GetCurrentTimestamp();
          if (creator_type == 1 && domain.creator.empty()) {
            domain.creator = current_user;
          }
          if (creator_type == 2) {
            EnsureSyntheticVisibleUser(&domain, current_user);
          }
          db.UpsertDomainCache(domain);
        }
      }
      has_remote_accessible_set = has_any_remote_list && all_remote_list_calls_ok;
    }
  }

  auto domains = db.GetDomains();

  // Filter domains based on user access
  std::vector<Domain> filtered_domains;
  for (const auto& domain : domains) {
    // Apply status filter
    if (!status_filter.empty() && domain.status != status_filter) {
      continue;
    }

    // Check access:
    // 1) If remote /api/domain/list was called successfully in this run, trust
    // that
    //    returned pubkey set (creatorType=1/2) as the authoritative visible
    //    set.
    // 2) Fallback to local creator/visible_user check when remote set is
    // unavailable.
    bool can_access = false;
    if (has_remote_accessible_set) {
      can_access = remote_accessible_domain_codes.find(domain.domain_code) !=
                   remote_accessible_domain_codes.end();
    } else {
      if (domain.creator == current_user) {
        can_access = true;
      } else {
        for (const auto& vu : domain.visible_users) {
          if (vu.auth_user_id == current_user) {
            can_access = true;
            break;
          }
        }
      }
    }

    if (can_access || current_user.empty()) {
      filtered_domains.push_back(domain);
    }
  }

  std::cout << std::endl;
  std::cout << "安全域列表 (共 " << filtered_domains.size() << " 个)" << std::endl;

  if (filtered_domains.empty()) {
    output::PrintInfo("暂无安全域数据。");
    return 0;
  }

  TablePrinter table;
  table.SetHeaders({"#", "安全域编号", "名称", "公钥", "状态", "创建时间"});

  int index = 1;
  for (const auto& domain : filtered_domains) {
    std::string status = domain.status.empty() ? "未知" : domain.status;
    table.AddRow({std::to_string(index++), domain.domain_code, domain.name, domain.public_key,
                  status, domain.created_at});
  }

  if (format == "json") {
    table.PrintJson();
  } else {
    table.Print();
  }

  return 0;
}

void ListCommand::PrintHelp() const {
  std::cout << "查看安全域列表 (dv domain list)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv domain list [选项]" << std::endl;
  std::cout << "说明: 展示我创建的安全域，以及他人创建但共享给我的安全域" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  --status <状态>  按状态筛选: running/closed" << std::endl;
  std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv domain list" << std::endl;
  std::cout << "  dv domain list --status running" << std::endl;
  std::cout << "  dv domain list --format json" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeListCommand() { return std::make_unique<ListCommand>(); }

int List(const CommandOptions& options) {
  return ListCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace domain_commands
