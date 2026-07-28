#include "web/json_mapper.h"

#include <QJsonDocument>

namespace web {
namespace {

// created_at/updated_at 在 dscc 里是秒级时间戳。除原始数值外一并给出格式化文案，
// 免得前端各处重复实现时间格式（与 CLI 的显示保持一致）。
void PutTimestamp(QJsonObject* object, const QString& key, uint64_t timestamp) {
  object->insert(key, static_cast<qint64>(timestamp));
  object->insert(key + QStringLiteral("Text"), bridge::FormatTimestamp(timestamp));
}

}  // namespace

QJsonObject ToJson(const dscc::VisibleUserInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("account"), info.account);
  object.insert(QStringLiteral("authUserId"), info.auth_user_id);
  object.insert(QStringLiteral("authUserName"), info.auth_user_name);
  object.insert(QStringLiteral("displayName"), info.display_name);
  return object;
}

QJsonObject ToJson(const dscc::DomainInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("domainCode"), info.domain_code);
  object.insert(QStringLiteral("domainName"), info.domain_name);
  object.insert(QStringLiteral("remarks"), info.remarks);
  object.insert(QStringLiteral("payType"), info.pay_type);
  object.insert(QStringLiteral("payerText"), bridge::PayerText(info.pay_type));
  object.insert(QStringLiteral("domainType"), static_cast<int>(info.domain_type));
  object.insert(QStringLiteral("domainStatus"), static_cast<int>(info.domain_status));
  object.insert(QStringLiteral("statusText"), bridge::DomainStatusText(info));
  object.insert(QStringLiteral("syncStatus"), static_cast<int>(info.sync_status));
  object.insert(QStringLiteral("isArchived"), info.is_archived != 0);
  object.insert(QStringLiteral("creatorUserId"), info.creator_user_id);
  object.insert(QStringLiteral("creatorUserName"), info.creator_user_name);
  object.insert(QStringLiteral("creatorDisplayName"), info.creator_display_name);
  object.insert(QStringLiteral("visibleUsers"), ToJsonArray(info.visible_users));
  PutTimestamp(&object, QStringLiteral("createdAt"), info.created_at);
  PutTimestamp(&object, QStringLiteral("updatedAt"), info.updated_at);
  // 安全域私钥绝不出网关：它是域内数据解密的根凭据，浏览器侧任何场景都不需要。
  object.insert(QStringLiteral("domainPubKey"), info.domain_pub_key);
  return object;
}

QJsonObject ToJson(const dscc::InstanceApplyFileInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("fileName"), info.file_name);
  object.insert(QStringLiteral("filePath"), info.file_path);
  object.insert(QStringLiteral("fileCode"), info.file_code);
  object.insert(QStringLiteral("fileHash"), info.file_hash);
  object.insert(QStringLiteral("fileSize"), static_cast<qint64>(info.file_size));
  object.insert(QStringLiteral("isMaster"), info.is_master);
  return object;
}

QJsonObject ToJson(const dscc::InstanceInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("instanceCode"), info.instance_code);
  object.insert(QStringLiteral("domainCode"), info.domain_code);
  object.insert(QStringLiteral("instanceName"), info.instance_name);
  object.insert(QStringLiteral("totalRunTime"), info.total_run_time);
  object.insert(QStringLiteral("volumnId"), info.volumn_id);
  object.insert(QStringLiteral("volumnSize"), static_cast<qint64>(info.volumn_size));
  object.insert(QStringLiteral("diskPartition"), info.disk_partition);
  object.insert(QStringLiteral("creatorUserId"), info.creator_user_id);
  object.insert(QStringLiteral("instanceStatus"), static_cast<int>(info.instance_status));
  object.insert(QStringLiteral("statusText"), bridge::InstanceStatusText(info.instance_status));
  object.insert(QStringLiteral("syncStatus"), static_cast<int>(info.sync_status));
  object.insert(QStringLiteral("domainId"), info.domain_id);
  object.insert(QStringLiteral("expireAt"), static_cast<qint64>(info.expire_at));
  object.insert(QStringLiteral("applyFiles"), ToJsonArray(info.instance_apply_files));
  PutTimestamp(&object, QStringLiteral("createdAt"), info.created_at);
  return object;
}

QJsonObject ToJson(const dscc::AuditInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("applyCode"), info.apply_code);
  object.insert(QStringLiteral("applicantUserId"), info.applicant_user_id);
  object.insert(QStringLiteral("fileCode"), info.file_code);
  object.insert(QStringLiteral("fileName"), info.file_name);
  object.insert(QStringLiteral("fileHash"), info.file_hash);
  object.insert(QStringLiteral("fileSize"), static_cast<qint64>(info.file_size));
  object.insert(QStringLiteral("status"), static_cast<int>(info.status));
  object.insert(QStringLiteral("statusText"), bridge::AuditStatusText(info.status));
  object.insert(QStringLiteral("instanceCode"), info.instance_code);
  PutTimestamp(&object, QStringLiteral("createdAt"), info.created_at);
  return object;
}

QJsonObject ToJson(const dscc::MessageInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("messageCode"), info.message_code);
  object.insert(QStringLiteral("recipient"), info.recipient);
  object.insert(QStringLiteral("content"), info.content);
  object.insert(QStringLiteral("type"), static_cast<int>(info.type));
  object.insert(QStringLiteral("readStatus"), static_cast<int>(info.read_status));
  object.insert(QStringLiteral("unread"), info.read_status == 0);
  PutTimestamp(&object, QStringLiteral("time"), info.time);
  PutTimestamp(&object, QStringLiteral("createdAt"), info.created_at);
  return object;
}

QJsonObject ToJson(const bridge::EventInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("type"), info.type);
  object.insert(QStringLiteral("pid"), static_cast<qint64>(info.pid));
  object.insert(QStringLiteral("tgid"), static_cast<qint64>(info.tgid));
  object.insert(QStringLiteral("domainId"), info.domain_id);
  object.insert(QStringLiteral("isRead"), info.is_read);
  object.insert(QStringLiteral("timestamp"), static_cast<qint64>(info.timestamp));
  object.insert(QStringLiteral("execPath"), info.exec_path);
  object.insert(QStringLiteral("filePath"), info.file_path);
  return object;
}

QJsonObject ToJson(const bridge::InstanceStatusInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("instanceCode"), info.instance_code);
  object.insert(QStringLiteral("domainId"), info.domain_id);
  object.insert(QStringLiteral("mountPoint"), info.mount_point);
  object.insert(QStringLiteral("state"), info.state);
  object.insert(QStringLiteral("running"), info.state == 1);
  object.insert(QStringLiteral("lastEventTs"), static_cast<qint64>(info.last_event_ts));
  return object;
}

std::string Dump(const QJsonObject& object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

std::string Dump(const QJsonArray& array) {
  return QJsonDocument(array).toJson(QJsonDocument::Compact).toStdString();
}

std::string ErrorBody(int code, const QString& message) {
  QJsonObject object;
  object.insert(QStringLiteral("code"), code);
  object.insert(QStringLiteral("message"), message);
  return Dump(object);
}

int HttpStatusForCode(int status_code) {
  switch (status_code) {
    case 0:
      return 200;
    case 2:
      return 400;
    case 3:
      return 401;
    case 4:
      return 403;
    case 5:
      return 404;
    case 6:
    case 7:
      return 409;
    default:
      return 500;
  }
}

}  // namespace web
