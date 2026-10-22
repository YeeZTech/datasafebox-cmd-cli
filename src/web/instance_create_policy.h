#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_INSTANCE_CREATE_POLICY_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_INSTANCE_CREATE_POLICY_H_
#include <QJsonObject>
namespace web {
// HTTP creation deliberately remains device-only, even with a valid diskPartition.
inline bool IsDeviceOnlyInstanceCreate(const QJsonObject& body) {
  for (const char* key : {"directoryPath", "directory_path", "path"}) {
    if (body.contains(QLatin1String(key))) return false;
  }
  if (body.contains(QStringLiteral("storage_mode"))) return false;
  if (!body.contains(QStringLiteral("storageMode"))) return true;
  const auto mode = body.value(QStringLiteral("storageMode"));
  return mode.isString() && mode.toString() == QStringLiteral("encrypted_device");
}
}  // namespace web
#endif
