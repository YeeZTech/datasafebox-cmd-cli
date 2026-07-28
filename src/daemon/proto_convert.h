#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_PROTO_CONVERT_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_PROTO_CONVERT_H_

// Flat conversions between dscc::* (CoreLib) and dvagent.v1::* (proto). The
// field layouts intentionally mirror each other so each function is a plain
// copy. Used only on the daemon side (the only side that links CoreLib).

#include <QString>

#include "dscc/core/interface/user_assets.h"
#include "dvagent.pb.h"

namespace daemon_convert {

inline std::string S(const QString& v) { return v.toStdString(); }

inline void Fill(dvagent::v1::VisibleUserInfo* out, const dscc::VisibleUserInfo& in) {
  out->set_account(S(in.account));
  out->set_auth_user_id(S(in.auth_user_id));
  out->set_auth_user_name(S(in.auth_user_name));
  out->set_display_name(S(in.display_name));
}

inline void Fill(dvagent::v1::DomainInfo* out, const dscc::DomainInfo& in) {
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
}

inline void Fill(dvagent::v1::InstanceApplyFileInfo* out, const dscc::InstanceApplyFileInfo& in) {
  out->set_file_name(S(in.file_name));
  out->set_file_path(S(in.file_path));
  out->set_file_code(S(in.file_code));
  out->set_file_hash(S(in.file_hash));
  out->set_file_size(in.file_size);
  out->set_is_master(in.is_master);
}

inline void Fill(dvagent::v1::InstanceInfo* out, const dscc::InstanceInfo& in) {
  out->set_instance_code(S(in.instance_code));
  out->set_domain_code(S(in.domain_code));
  out->set_instance_name(S(in.instance_name));
  out->set_total_run_time(in.total_run_time);
  out->set_volumn_id(S(in.volumn_id));
  out->set_volumn_size(in.volumn_size);
  out->set_disk_partition(S(in.disk_partition));
  out->set_creator_user_id(S(in.creator_user_id));
  out->set_instance_status(in.instance_status);
  out->set_sync_status(in.sync_status);
  out->set_created_at(in.created_at);
  out->set_domain_id(in.domain_id);
  out->set_expire_at(in.expire_at);
  for (const auto& f : in.instance_apply_files) {
    Fill(out->add_instance_apply_files(), f);
  }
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
inline dscc::InstanceInfo ToInstanceInfo(const dvagent::v1::InstanceInfo& in) {
  dscc::InstanceInfo out;
  out.instance_code = QString::fromStdString(in.instance_code());
  out.domain_code = QString::fromStdString(in.domain_code());
  out.instance_name = QString::fromStdString(in.instance_name());
  out.disk_partition = QString::fromStdString(in.disk_partition());
  out.volumn_id = QString::fromStdString(in.volumn_id());
  out.volumn_size = in.volumn_size();
  return out;
}

}  // namespace daemon_convert

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_PROTO_CONVERT_H_
