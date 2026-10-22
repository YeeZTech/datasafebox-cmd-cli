#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_PROTO_CONVERT_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_PROTO_CONVERT_H_

// Flat conversions between dscc::* (CoreLib) and dvagent.v1::* (proto). The
// field layouts intentionally mirror each other so each function is a plain
// copy. Used only on the daemon side (the only side that links CoreLib).

#include <QString>
#include <functional>

#include "daemon/instance_locality.h"
#include "dscc/core/interface/user_assets.h"
#include "dscc/core/ops/validation.h"
#include "dscc/core/storage/instance_paths.h"
#include "dvagent.pb.h"

namespace daemon_convert {

inline std::string S(const QString& v) { return v.toStdString(); }

// 下发安全域/实例时要补的那几个字段，都**不在** CoreLib 的数据结构里——它们是
// "针对当前登录用户"和"针对这台机器此刻的状态"算出来的：
//   can_manage   : 当前用户是不是创建者（dscc::ops::IsDomainManager）
//   creator_name : auth_user_id 解析成人看得懂的名字
//   mount_point / mounted : 按 CoreLib 的命名约定算出挂载点，再查挂载表
//
// 算在守护进程一处、随数据一起下发，是为了让 dv / dvwebd / 浏览器三方拿到同一个
// 答案。此前它们各自计算，口径不一致（同一个账号在一个入口看得到按钮、另一个
// 看不到），且都在用字符串前缀反推 CoreLib 的挂载命名。
struct FillContext {
  QString current_user_id;
  // auth_user_id -> 可展示名；解析不出返回空串（Fill 会回落到 auth_user_id）。
  std::function<QString(const QString&)> resolve_name;

  QString NameOf(const QString& auth_user_id) const {
    if (auth_user_id.trimmed().isEmpty()) {
      return QString();
    }
    if (resolve_name) {
      const QString resolved = resolve_name(auth_user_id).trimmed();
      if (!resolved.isEmpty()) {
        return resolved;
      }
    }
    return auth_user_id;
  }
};

inline void Fill(dvagent::v1::VisibleUserInfo* out, const dscc::VisibleUserInfo& in) {
  out->set_account(S(in.account));
  out->set_auth_user_id(S(in.auth_user_id));
  out->set_auth_user_name(S(in.auth_user_name));
  out->set_display_name(S(in.display_name));
}

inline void Fill(dvagent::v1::DomainInfo* out, const dscc::DomainInfo& in, const FillContext& ctx) {
  out->set_domain_code(S(in.domain_code));
  out->set_domain_name(S(in.domain_name));
  out->set_domain_pub_key(S(in.domain_pub_key));
  out->set_domain_pri_key(S(in.domain_pri_key));
  out->set_remarks(S(in.remarks));
  out->set_pay_type(in.pay_type);
  out->set_domain_type(in.domain_type);
  for (const auto& u : in.visible_users) {
    Fill(out->add_visible_users(), u);
  }
  out->set_domain_status(in.domain_status);
  out->set_sync_status(in.sync_status);
  out->set_is_archived(in.is_archived);
  out->set_creator_user_id(S(in.creator_user_id));
  out->set_creator_user_name(S(in.creator_user_name));
  out->set_creator_display_name(S(in.creator_display_name));
  out->set_created_at(in.created_at);
  out->set_updated_at(in.updated_at);
  out->set_can_manage(dscc::ops::IsDomainManager(in.creator_user_id, ctx.current_user_id));
  out->set_creator_name(S(ctx.NameOf(in.creator_user_id)));
}

inline void Fill(dvagent::v1::InstanceApplyFileInfo* out, const dscc::InstanceApplyFileInfo& in) {
  out->set_file_name(S(in.file_name));
  out->set_file_path(S(in.file_path));
  out->set_file_code(S(in.file_code));
  out->set_file_hash(S(in.file_hash));
  out->set_file_size(in.file_size);
  out->set_is_master(in.is_master);
  // 细粒度条目才带命令行；按路径授权的条目不落这个子消息。
  if (!in.argv_spec.IsEmpty()) {
    auto* argv_whitelist = out->mutable_argv_whitelist();
    for (const QString& argument : in.argv_spec.argv) {
      argv_whitelist->add_argv(S(argument));
    }
    argv_whitelist->set_match_mode(static_cast<uint32_t>(in.argv_spec.match_mode));
    for (const int index : in.argv_spec.arg_file_indexes) {
      argv_whitelist->add_arg_file_indexes(static_cast<uint32_t>(index));
    }
  }
}

// 线上表示 -> dscc::ArgvWhitelistSpec。argv 为空即"没有 argv 约束"，也就是
// 原来的按路径授权，正是 CoreLib 那边空 spec 的含义。
inline dscc::ArgvWhitelistSpec FromProto(const dvagent::v1::ArgvWhitelist& in) {
  dscc::ArgvWhitelistSpec spec;
  for (const auto& argument : in.argv()) {
    spec.argv.push_back(QString::fromStdString(argument));
  }
  if (spec.argv.isEmpty()) {
    return spec;
  }
  spec.match_mode = static_cast<int>(in.match_mode());
  for (const auto index : in.arg_file_indexes()) {
    spec.arg_file_indexes.push_back(static_cast<int>(index));
  }
  return spec;
}

inline void Fill(dvagent::v1::InstanceInfo* out, const dscc::InstanceInfo& in,
                 const FillContext& ctx) {
  out->set_instance_code(S(in.instance_code));
  out->set_domain_code(S(in.domain_code));
  out->set_instance_name(S(in.instance_name));
  out->set_total_run_time(in.total_run_time);
  out->set_volumn_id(S(in.volumn_id));
  out->set_volumn_size(in.volumn_size);
  out->set_disk_partition(S(in.disk_partition));
  out->set_storage_mode(static_cast<dvagent::v1::InstanceStorageMode>(in.storage_mode));
  out->set_directory_path(S(in.directory_path));
  out->set_access_active(in.access_active);
  out->set_directory_available(in.directory_available);
  out->set_creator_user_id(S(in.creator_user_id));
  out->set_instance_status(in.instance_status);
  out->set_sync_status(in.sync_status);
  out->set_created_at(in.created_at);
  out->set_domain_id(in.domain_id);
  out->set_expire_at(in.expire_at);
  for (const auto& f : in.instance_apply_files) {
    Fill(out->add_instance_apply_files(), f);
  }
  out->set_can_manage(dscc::ops::IsInstanceManager(in.creator_user_id, ctx.current_user_id));
  out->set_creator_name(S(ctx.NameOf(in.creator_user_id)));
  // 挂载点按 CoreLib 的命名约定算，是否真挂着查挂载表——两者都不再由客户端拼。
  // 挂载表要整表扫一遍，而 locality 的第一判据也是"挂没挂上"：查一次，两处共用。
  // 这里是列表页每个实例都会走的路径，多扫一遍就是成倍的开销。
  const std::string mount_point = dscc::storage::RootPathForInstance(in);
  const bool mounted = in.storage_mode == dscc::InstanceStorageMode::kEncryptedDevice &&
                       dscc::storage::ResolveInstancePath(mount_point).mounted;
  out->set_mount_point(mount_point);
  out->set_mounted(mounted);
  // 数据卷在不在本机。和 mounted 一样是"这台机器此刻的状态"，同样算在一处下发，
  // 免得三个入口各自去猜一个从别的机器同步过来的实例该不该能点启动/删除。
  out->set_locality(ProbeInstanceLocality(in, mounted));
}

inline void Fill(dvagent::v1::AuditInfo* out, const dscc::AuditInfo& in) {
  out->set_apply_code(S(in.apply_code));
  out->set_applicant_user_id(S(in.applicant_user_id));
  out->set_file_code(S(in.file_code));
  out->set_file_name(S(in.file_name));
  out->set_file_hash(S(in.file_hash));
  out->set_file_size(in.file_size);
  out->set_status(in.status);
  out->set_created_at(in.created_at);
  out->set_instance_code(S(in.instance_code));
  out->set_expire_at(in.expire_at);
  out->set_is_master(in.is_master);
}

inline void Fill(dvagent::v1::MessageInfo* out, const dscc::MessageInfo& in) {
  out->set_recipient(S(in.recipient));
  out->set_message_code(S(in.message_code));
  out->set_content(S(in.content));
  out->set_type(in.type);
  out->set_time(in.time);
  out->set_read_status(in.read_status);
  out->set_created_at(in.created_at);
}

// Build a dscc::InstanceInfo for CreateInstance from the proto request.
inline bool IsValidInstanceCreateStorage(const dvagent::v1::InstanceInfo& in) {
  if (!dvagent::v1::InstanceStorageMode_IsValid(in.storage_mode())) return false;
  if (in.storage_mode() == dvagent::v1::INSTANCE_STORAGE_MODE_DIRECTORY) {
    return !in.directory_path().empty() && in.directory_path()[0] == '/' &&
           in.directory_path() != "/" && in.directory_path().find(char(0)) == std::string::npos &&
           in.disk_partition().empty() && in.volumn_id().empty();
  }
  return !QString::fromStdString(in.disk_partition()).trimmed().isEmpty() &&
         in.directory_path().empty();
}

inline dscc::InstanceInfo ToInstanceInfo(const dvagent::v1::InstanceInfo& in) {
  dscc::InstanceInfo out;
  out.instance_code = QString::fromStdString(in.instance_code());
  out.domain_code = QString::fromStdString(in.domain_code());
  out.instance_name = QString::fromStdString(in.instance_name());
  out.disk_partition = QString::fromStdString(in.disk_partition());
  // The RPC boundary validates the enum; never coerce it to device mode.
  out.storage_mode = static_cast<dscc::InstanceStorageMode>(in.storage_mode());
  out.directory_path = QString::fromStdString(in.directory_path());
  // access_active / directory_available are core-derived, not request inputs.
  out.volumn_id = QString::fromStdString(in.volumn_id());
  out.volumn_size = in.volumn_size();
  return out;
}

}  // namespace daemon_convert

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_PROTO_CONVERT_H_
