#ifndef DATASAFEBOX_CMD_CLI_SRC_CONFIG_CLI_CONFIG_H_
#define DATASAFEBOX_CMD_CLI_SRC_CONFIG_CLI_CONFIG_H_

#include <QString>

// 单个 dv 二进制内置 test/prod 两套服务配置（与桌面客户端 AppConfig.h 的
// 双 Profile 设计同构），运行时选择当前环境。优先级：
//   --env 单次覆盖  >  DV_ENV 环境变量  >  持久化默认(config.ini)  >  内置默认(prod)
// 数据目录按环境隔离（见 app_paths），两环境可同时保持登录、随时互切。
namespace cli_config {

// 一套环境的服务端点。值在编译期由 CMake 以 <ENV>_<KEY> 宏注入。
struct ServerProfile {
  const char* id;                 // "prod" / "test"，持久化标识，不可更改
  const char* api_base_url;       // 后端 API（同时作 DSCC domain manager / server_url）
  const char* sso_url;            // Casdoor SSO（同时作 DSCC 用户查询服务）
  const char* openbao_url;        // OpenBao KMS
  const char* casdoor_client_id;  // CLI 登录用 Casdoor 客户端 ID
  const char* casdoor_redirect_uri;
  const char* casdoor_state_url;
  // 加密文件点对点传输的信令服务（file-transfer-go）根地址。
  // 为空表示该环境未部署传输服务，`dv transfer recv` 在该环境下不可用。
  const char* transfer_signal_url;
  // Soketi 实时消息推送 WebSocket 基地址与 App Key。任一为空时自动降级为轮询同步。
  const char* soketi_ws_url;
  const char* soketi_app_key;
  // 崩溃/错误上报的 Sentry DSN。为空表示该环境不上报（telemetry::Init 变 no-op）。
  // 两个环境通常填同一个 DSN——Sentry 侧是同一个 project，靠 environment 区分。
  const char* sentry_dsn;
};

// 仅 "test" / "prod" 为合法值（大小写不敏感由调用方先归一化）。
bool IsValidEnvId(const QString& env);

// 设置/清除本次进程的 --env 覆盖。传空串清除。由命令解析层在分发前调用。
void SetEnvOverride(const QString& env);

// 当前生效环境 id（按上述优先级解析；每次调用读取最新持久化值）。
QString CurrentEnvId();

// 持久化的默认环境（config.ini，所有环境共享）。未设置/非法时返回空串。
QString PersistedEnvId();
bool SetPersistedEnvId(const QString& env, QString* error = nullptr);

// 按 id 取 Profile；未知 id 回退到 prod。
const ServerProfile& ProfileFor(const QString& env);
// 当前生效 Profile = ProfileFor(CurrentEnvId())。
const ServerProfile& CurrentProfile();

}  // namespace cli_config

#endif  // DATASAFEBOX_CMD_CLI_SRC_CONFIG_CLI_CONFIG_H_
