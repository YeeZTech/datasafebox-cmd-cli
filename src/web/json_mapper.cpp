#include "web/json_mapper.h"

#include <QJsonArray>
#include <QJsonDocument>

#include "bridge/argv_whitelist_input.h"
#include "utils/expire_date.h"
#include "utils/utils.h"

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
  // 由守护进程统一算好：canManage 是"当前用户能否管理"，creatorName 是创建者
  // 的可展示名。前端不要再自己比 creatorUserId、也不要再写一套名字回落顺序。
  object.insert(QStringLiteral("canManage"), info.can_manage);
  object.insert(QStringLiteral("creatorName"), info.creator_name);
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
  // 细粒度条目：把授权到底批了什么摊开给前端，而不是只给一个可执行文件名。
  if (!info.argv_spec.IsEmpty()) {
    QJsonArray argv;
    for (const QString& argument : info.argv_spec.argv) {
      argv.push_back(argument);
    }
    QJsonArray arg_file_indexes;
    for (const int index : info.argv_spec.arg_file_indexes) {
      arg_file_indexes.push_back(index);
    }
    object.insert(QStringLiteral("argv"), argv);
    object.insert(QStringLiteral("matchMode"),
                  info.argv_spec.match_mode == dscc::ArgvWhitelistSpec::kMatchPrefix
                      ? QStringLiteral("prefix")
                      : QStringLiteral("exact"));
    object.insert(QStringLiteral("argFileIndexes"), arg_file_indexes);
    object.insert(QStringLiteral("cmdlineText"), bridge::FormatCommandLine(info.argv_spec));
  }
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
  object.insert(QStringLiteral("storageMode"),
                info.storage_mode == dscc::InstanceStorageMode::kDirectory
                    ? QStringLiteral("directory")
                    : info.storage_mode == dscc::InstanceStorageMode::kEncryptedDevice
                          ? QStringLiteral("encrypted_device")
                          : QStringLiteral("unknown"));
  object.insert(QStringLiteral("directoryPath"), info.directory_path);
  object.insert(QStringLiteral("accessActive"), info.access_active);
  object.insert(QStringLiteral("directoryAvailable"), info.directory_available);
  object.insert(QStringLiteral("creatorUserId"), info.creator_user_id);
  // 由守护进程统一算好：canManage 是"当前用户能否管理"，creatorName 是创建者
  // 的可展示名。前端不要再自己比 creatorUserId、也不要再写一套名字回落顺序。
  object.insert(QStringLiteral("canManage"), info.can_manage);
  object.insert(QStringLiteral("creatorName"), info.creator_name);
  // 挂载点/是否挂载由守护进程按 CoreLib 的命名约定算出，前端不要拼 "/mnt/"+编号。
  object.insert(QStringLiteral("mountPoint"), info.mount_point);
  object.insert(QStringLiteral("mounted"), info.mounted);
  // 数据卷在不在这台机器上。与 mounted 正交：mounted 说"挂上了没有"，
  // locality 说"能不能挂"。同一账号多机登录时，从别处同步来的实例在本机没有盘。
  object.insert(QStringLiteral("locality"), info.locality);
  object.insert(QStringLiteral("localityReason"), bridge::InstanceLocalityReasonText(info));
  object.insert(QStringLiteral("instanceStatus"), static_cast<int>(info.instance_status));
  object.insert(QStringLiteral("statusText"), bridge::InstanceStatusText(info));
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
  // 一条白名单申请展开成多条：主程序、命令行本身、被内容锁定的参数文件、ldd
  // 依赖。前端要「一条申请一行」，就得认得出哪条是主程序——状态、时限、可移除
  // 的 fileCode 都以它为准。
  object.insert(QStringLiteral("isMaster"), info.is_master);
  // 细粒度申请里有一条"文件"其实是命令行本身：后端只存得下 fileName/fileHash，
  // 于是整条命令行就放在 fileName 里。前端要按命令行展示它，别当文件名。
  QString cmdline;
  int match_mode = 0;
  if (bridge::ParseArgvDisplay(info.file_name, &cmdline, &match_mode)) {
    object.insert(QStringLiteral("cmdlineText"), cmdline);
    object.insert(QStringLiteral("matchMode"), match_mode == dscc::ArgvWhitelistSpec::kMatchPrefix
                                                   ? QStringLiteral("prefix")
                                                   : QStringLiteral("exact"));
  }
  // 授权期限：0 = 永久。文案走 utils::FormatExpireDate 而不是 PutTimestamp——期限是
  // 后端以 GMT+8 存储的"当日 23:59:59"，按本机时区渲染会在 UTC 主机上整体推后 8 小时，
  // 显示出与用户输入不同的日期（同 dv audit whitelist-detail 的"有效期至"）。
  object.insert(QStringLiteral("expireAt"), static_cast<qint64>(info.expire_at));
  object.insert(QStringLiteral("expireAtText"),
                QString::fromStdString(utils::FormatExpireDate(info.expire_at)));
  object.insert(QStringLiteral("applyReason"), info.apply_reason);
  object.insert(QStringLiteral("rejectReason"), info.reject_reason);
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

QJsonObject ToJson(const bridge::DataChangeInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("kind"), info.kind);
  object.insert(QStringLiteral("eventType"), info.event_type);
  object.insert(QStringLiteral("messageCode"), info.message_code);
  object.insert(QStringLiteral("message"), info.message);
  return object;
}

QString FormatBytes(quint64 bytes) {
  // 只此一份实现（utils），与 dv 的表格输出同源——同一个容量在命令行与网页上
  // 必须显示成同一个数。
  return QString::fromStdString(utils::FormatBytes(bytes));
}

QJsonObject ToJson(const bridge::DirEntryInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("name"), info.name);
  object.insert(QStringLiteral("path"), info.path);
  object.insert(QStringLiteral("isDir"), info.is_dir);
  object.insert(QStringLiteral("isSymlink"), info.is_symlink);
  object.insert(QStringLiteral("size"), static_cast<qint64>(info.size));
  object.insert(QStringLiteral("sizeText"), info.is_dir ? QString() : FormatBytes(info.size));
  PutTimestamp(&object, QStringLiteral("modifiedAt"), info.modified_at);
  object.insert(QStringLiteral("readable"), info.readable);
  return object;
}

QJsonObject ToJson(const bridge::BlockDeviceInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("path"), info.path);
  object.insert(QStringLiteral("name"), info.name);
  object.insert(QStringLiteral("sizeBytes"), static_cast<qint64>(info.size_bytes));
  object.insert(QStringLiteral("sizeText"), FormatBytes(info.size_bytes));
  object.insert(QStringLiteral("fsType"), info.fs_type);
  object.insert(QStringLiteral("label"), info.label);
  object.insert(QStringLiteral("model"), info.model);
  object.insert(QStringLiteral("mountPoint"), info.mount_point);
  object.insert(QStringLiteral("removable"), info.removable);
  object.insert(QStringLiteral("eligible"), info.eligible);
  object.insert(QStringLiteral("ineligibleReason"), info.ineligible_reason);
  return object;
}

QJsonObject ToJson(const bridge::ActiveTransferInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("transferId"), info.transfer_id);
  object.insert(QStringLiteral("direction"), info.direction);
  object.insert(QStringLiteral("filePath"), info.file_path);
  object.insert(QStringLiteral("fileName"), info.file_name);
  object.insert(QStringLiteral("roomCode"), info.room_code);
  object.insert(QStringLiteral("domainCode"), info.domain_code);
  object.insert(QStringLiteral("outputDir"), info.output_dir);
  object.insert(QStringLiteral("stage"), info.stage);
  object.insert(QStringLiteral("stageText"), JobStageText(static_cast<JobStage>(info.stage)));
  object.insert(QStringLiteral("processed"), static_cast<qint64>(info.processed));
  object.insert(QStringLiteral("total"), static_cast<qint64>(info.total));
  PutTimestamp(&object, QStringLiteral("startedAt"), static_cast<uint64_t>(info.started_at));
  return object;
}

QJsonObject ToJson(const bridge::EncryptRecordInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("id"), info.id);
  object.insert(QStringLiteral("domainCode"), info.domain_code);
  object.insert(QStringLiteral("srcPath"), info.src_path);
  object.insert(QStringLiteral("dstPath"), info.dst_path);
  object.insert(QStringLiteral("size"), static_cast<qint64>(info.size));
  object.insert(QStringLiteral("sizeText"), FormatBytes(info.size));
  PutTimestamp(&object, QStringLiteral("createdAt"), static_cast<uint64_t>(info.created_at));
  object.insert(QStringLiteral("ok"), info.ok);
  object.insert(QStringLiteral("error"), info.error);
  return object;
}

QJsonObject ToJson(const bridge::TransferRecordInfo& info) {
  QJsonObject object;
  object.insert(QStringLiteral("id"), info.id);
  object.insert(QStringLiteral("transferId"), info.transfer_id);
  object.insert(QStringLiteral("direction"), info.direction);
  object.insert(QStringLiteral("directionText"),
                info.direction == 2 ? QStringLiteral("接收") : QStringLiteral("发送"));
  object.insert(QStringLiteral("filePath"), info.file_path);
  object.insert(QStringLiteral("fileName"), info.file_name);
  object.insert(QStringLiteral("size"), static_cast<qint64>(info.size));
  object.insert(QStringLiteral("sizeText"), FormatBytes(info.size));
  object.insert(QStringLiteral("bytes"), static_cast<qint64>(info.bytes));
  object.insert(QStringLiteral("roomCode"), info.room_code);
  object.insert(QStringLiteral("domainCode"), info.domain_code);
  object.insert(QStringLiteral("instanceCode"), info.instance_code);
  PutTimestamp(&object, QStringLiteral("startedAt"), static_cast<uint64_t>(info.started_at));
  PutTimestamp(&object, QStringLiteral("finishedAt"), static_cast<uint64_t>(info.finished_at));
  object.insert(QStringLiteral("status"), info.status);
  object.insert(QStringLiteral("statusText"), TransferStatusText(info.status));
  object.insert(QStringLiteral("error"), info.error);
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
