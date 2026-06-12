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

class ImportFileCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "import"; }
  const char* Summary() const override { return "导入文件至实例"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ImportFileCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  std::string identifier = options.GetPositionalArg(0);
  std::string file_path = options.GetOption("f", options.GetOption("file"));

  if (identifier.empty()) {
    output::PrintError("请提供实例名称或编号");
    return 2;
  }
  if (file_path.empty()) {
    output::PrintError("请提供要导入的文件路径 (-f 或 --file)");
    return 2;
  }

  Database& db = Database::GetInstance();
  if (!db.Open()) {
    output::PrintError("无法连接到数据库");
    return 1;
  }

  int rc = 0;
  auto instance = ResolveInstance(db, identifier, rc);
  if (!instance) {
    return rc;
  }

  if (instance->status != "运行中") {
    output::PrintError("实例 \"" + instance->name + "\" 不在运行状态，无法导入文件");
    return 7;
  }

  if (!utils::FileExists(file_path)) {
    output::PrintError("文件不存在: " + file_path);
    return 9;
  }

  // Get domain detail to retrieve private key for decryption
  auto domain_detail = db.GetDomain(instance->domain_code);
  if (!domain_detail) {
    output::PrintError("无法获取安全域详情");
    return 5;
  }

  auto& api = api_client::Client::Instance();
  std::string token;
  if (api.Enabled()) {
    auto current_user_info = db.GetUserByAuthUserId(auth_commands::GetCurrentUser());
    if (current_user_info) {
      token = current_user_info->token;
    }
  }

  std::string file_name = utils::GetFileName(file_path);
  std::string dest_dir;
  std::string root_error;
  if (!utils::ResolveDiskRootDir(instance->disk_partition, dest_dir, root_error)) {
    output::PrintError("无法确定实例挂载目录，无法导入文件。原因: " + root_error);
    return 1;
  }
  if (!dest_dir.empty() && dest_dir.back() != '/' && dest_dir.back() != '\\') {
    dest_dir += "/";
  }

  // Check if it's a sealed file (encrypted)
  bool is_sealed_file =
      file_name.length() > 7 && file_name.substr(file_name.length() - 7) == ".sealed";

  // Determine destination file name
  std::string dest_file_name = file_name;
  if (is_sealed_file) {
    dest_file_name = file_name.substr(0, file_name.length() - 7);
  }
  std::string dest_path = dest_dir + dest_file_name;
  dest_path = encrypt_utils::EnsureUniquePath(dest_path);

  std::cout << std::endl;

  int result = 0;
  if (is_sealed_file) {
    std::string private_key_hex;
    if (!instance->extra.empty()) {
      auto extra_obj = json_helper::ParseJsonObject(instance->extra);
      auto forwarded_it = extra_obj.find(k_forwarded_skey_key);
      if (forwarded_it != extra_obj.end() && !forwarded_it->second.empty()) {
        if (!api.Enabled()) {
          output::PrintError("后端接口未启用，无法解析 forwarded_skey");
          return 1;
        }
        if (token.empty()) {
          output::PrintError("未获取到token，无法解析 forwarded_skey");
          return 1;
        }

        std::string auth_user_id;
        std::string resolve_error;
        if (!DomainKeyService::ResolveDomainCreatorAuthUserId(*domain_detail, auth_user_id,
                                                              resolve_error)) {
          output::PrintError("查询安全域创建者失败: " + resolve_error);
          return 1;
        }

        std::string decrypt_error;
        if (!DomainKeyService::DecryptForwardedSkeyToPrivateKeyHex(
                forwarded_it->second, auth_user_id, private_key_hex, decrypt_error)) {
          output::PrintError("解析 forwarded_skey 失败: " + decrypt_error);
          return 1;
        }
      } else {
        std::string decrypt_error;
        if (!DomainKeyService(db, api).ResolveStoredDomainPrivateKeyHex(
                token, *domain_detail, private_key_hex, decrypt_error)) {
          output::PrintError("解密安全域私钥失败: " + decrypt_error);
          return 1;
        }
      }
    } else {
      std::string decrypt_error;
      if (!DomainKeyService(db, api).ResolveStoredDomainPrivateKeyHex(
              token, *domain_detail, private_key_hex, decrypt_error)) {
        output::PrintError("解密安全域私钥失败: " + decrypt_error);
        return 1;
      }
    }

    if (private_key_hex.empty()) {
      output::PrintError("未找到安全域私钥，无法解密文件");
      return 5;
    }

    std::cout << "正在解密并导入文件..." << std::endl;
    result = encrypt_utils::DecryptFile(file_path, dest_path, private_key_hex);

    if (result != 0) {
      output::PrintError("文件解密失败，错误码: " + std::to_string(result));
      return 1;
    }

    std::cout << "████████████████████████████████████████ 100%" << std::endl;
    std::cout << std::endl;
    output::PrintSuccess("解密导入成功！");
  } else {
    // Unencrypted file - just copy
    std::cout << "正在导入文件..." << std::endl;
    result = encrypt_utils::CopyFile(file_path, dest_path);

    if (result != 0) {
      output::PrintError("文件复制失败");
      return 1;
    }

    std::cout << "████████████████████████████████████████ 100%" << std::endl;
    std::cout << std::endl;
    output::PrintSuccess("导入成功！");
  }

  std::cout << "源文件: " << file_path << std::endl;
  std::cout << "目标实例: " << instance->name << std::endl;
  std::cout << "目标文件: " << dest_path << std::endl;

  return 0;
}

void ImportFileCommand::PrintHelp() const {
  std::cout << "导入文件至实例 (dv instance import)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv instance import <实例名称或编号> [选项]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -f, --file <文件路径>  要导入的文件路径 (必填，可多次指定)" << std::endl;
  std::cout << std::endl;
  std::cout << "示例:" << std::endl;
  std::cout << "  dv instance import \"开发实例1\" -f /path/to/file.docx" << std::endl;
  std::cout << "  dv instance import \"开发实例1\" -f file1.xlsx -f file2.pdf" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeImportFileCommand() {
  return std::make_unique<ImportFileCommand>();
}

int ImportFile(const CommandOptions& options) {
  return ImportFileCommand().Run(cli_support::AppContext::Default(), options);
}

}  // namespace instance_commands
