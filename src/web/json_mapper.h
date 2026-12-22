#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_JSON_MAPPER_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_JSON_MAPPER_H_

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <string>

#include "cli/sdk_facade.h"
// JobStage / JobStageText / TransferStatusText：传输相关的展示文案与网关自己的
// 作业状态同源，故序列化层直接复用，而不是再抄一份枚举。
#include "web/job_registry.h"

// dscc::* 镜像结构 -> JSON。这一层在 Web 端承担 dv 里 utils/table_printer 的角色：
// 命令行把结果渲染成 ASCII 表格，网关则序列化成 JSON 交给浏览器渲染。
// 状态文案统一复用 sdk_facade.h 已有的展示辅助（DomainStatusText 等），确保
// Web 与 CLI 对同一状态给出完全一致的中文措辞。
namespace web {

QJsonObject ToJson(const dscc::VisibleUserInfo& info);
QJsonObject ToJson(const dscc::DomainInfo& info);
QJsonObject ToJson(const dscc::InstanceApplyFileInfo& info);
QJsonObject ToJson(const dscc::InstanceInfo& info);
QJsonObject ToJson(const dscc::AuditInfo& info);
QJsonObject ToJson(const dscc::MessageInfo& info);
QJsonObject ToJson(const bridge::EventInfo& info);
QJsonObject ToJson(const bridge::InstanceStatusInfo& info);
QJsonObject ToJson(const bridge::DataChangeInfo& info);
QJsonObject ToJson(const bridge::DirEntryInfo& info);
QJsonObject ToJson(const bridge::BlockDeviceInfo& info);
QJsonObject ToJson(const bridge::ActiveTransferInfo& info);
QJsonObject ToJson(const bridge::EncryptRecordInfo& info);
QJsonObject ToJson(const bridge::TransferRecordInfo& info);

// 字节数的中文展示（"1.2 GB"）。放在这里而不是让前端各处自己算：同一个容量在
// 磁盘选择器、文件列表、传输进度里出现三次，各写一遍就会有三套舍入规则。
QString FormatBytes(quint64 bytes);

template <typename T>
QJsonArray ToJsonArray(const QList<T>& items) {
  QJsonArray array;
  for (const auto& item : items) {
    array.append(ToJson(item));
  }
  return array;
}

// 紧凑序列化（HTTP 响应体）。
std::string Dump(const QJsonObject& object);
std::string Dump(const QJsonArray& array);

// 统一错误体：{"code":<StatusReply.code>,"message":"..."}，与 dv 的退出码同源。
std::string ErrorBody(int code, const QString& message);

// StatusReply.code -> HTTP 状态码。映射与 dv 的退出码约定同源（见设计文档
// 「命令行客户端」章的退出码表）：0 成功；2 参数；3 未登录；4 权限；5 未找到；
// 6 重名；7 状态非法；其余归一为 500。
int HttpStatusForCode(int status_code);

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_JSON_MAPPER_H_
