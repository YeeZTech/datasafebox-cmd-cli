#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_APP_PATHS_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_APP_PATHS_H_

#include <QString>

// 本地数据目录布局（与桌面客户端保持一致的 DSCC 数据组织方式，并按环境隔离）:
//   <base>/config.ini                                   共享:持久化的默认环境
//   <base>/<env>/meta.db                                AppAssets 元数据库
//   <base>/<env>/session.json                           CLI 登录会话
//   <base>/<env>/users/<sha256(user_id)>/domain.db      各用户的 DSCC 域数据库
//   <base>/<env>/logs/dscc-core.log                     DSCC 核心日志
// base 取 $DV_DATA_DIR，未设置时为 ~/.local/share/dv；env 由 cli_config 解析
// （test/prod）。config.ini 位于 base 下、所有环境共享，故不随环境切换而隔离。
namespace app_paths {

// 数据根的共享上一级（不含环境段）。config.ini 落在此处。
QString BaseDir();
// 当前环境的数据根：<base>/<env>。
QString DataRoot();
// 环境选择持久化文件：<base>/config.ini（共享）。
QString ConfigFilePath();

QString MetaDbPath();
QString SessionFilePath();
QString CoreLogPath();
QString UserDomainDbPath(const QString& user_id);

// Sentry 的本地缓存/发送队列目录：<dataRoot>/sentry/<app_name>。
// 按二进制名分子目录是必须的：dv 与 dvagentd 都钉在 HOME=/root，共享同一个
// 数据根，两个进程指向同一个 Sentry 数据库会互相踩。dvwebd 的 HOME 是
// /var/lib/dvweb，其单元文件 ProtectSystem=strict 只放行了这一个可写路径，
// 所以路径必须落在数据根内才写得进去。
QString SentryDbPath(const QString& app_name);

// 确保当前环境的 data_root 与日志目录存在。
bool EnsureDataRoot(QString* error = nullptr);

}  // namespace app_paths

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_APP_PATHS_H_
