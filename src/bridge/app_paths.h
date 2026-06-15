#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_APP_PATHS_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_APP_PATHS_H_

#include <QString>

// 本地数据目录布局（与桌面客户端保持一致的 DSCC 数据组织方式）:
//   <data_root>/meta.db                          AppAssets 元数据库
//   <data_root>/session.json                     CLI 登录会话
//   <data_root>/users/<sha256(user_id)>/domain.db  各用户的 DSCC 域数据库
//   <data_root>/logs/dscc-core.log               DSCC 核心日志
// data_root 取 $DV_DATA_DIR，未设置时为 ~/.local/share/dv。
namespace app_paths {

QString DataRoot();
QString MetaDbPath();
QString SessionFilePath();
QString CoreLogPath();
QString UserDomainDbPath(const QString& user_id);

// 确保 data_root 与日志目录存在。
bool EnsureDataRoot(QString* error = nullptr);

}  // namespace app_paths

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_APP_PATHS_H_
