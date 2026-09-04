#ifndef DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_SUPPORT_H_
#define DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_SUPPORT_H_

#include <QString>
#include <optional>
#include <string>

#include "app_context.h"
#include "bridge/session_store.h"
#include "command_parser.h"
#include "telemetry/sentry_client.h"
#include "utils/table_printer.h"

namespace cli_support {

constexpr int kGeneralErrorCode = 1;
constexpr int kUnknownActionErrorCode = 2;
constexpr int kLoginRequiredErrorCode = 3;
constexpr int kPermissionErrorCode = 4;
constexpr int kNotFoundErrorCode = 5;
constexpr int kInvalidStateErrorCode = 7;
// 目标属于用户安全域而非典枢安全域（`dv instance resolve` 的域类型校验）。
constexpr int kDomainTypeMismatchErrorCode = 8;

// std::string(UTF-8) 与 QString 互转，命令层统一经此转换。
inline QString ToQ(const std::string& value) { return QString::fromStdString(value); }
inline std::string ToStd(const QString& value) { return value.toStdString(); }

struct RuntimeOptions {
  RuntimeOptions() {}
  // 需要已登录（读取本地会话）。
  bool require_login = true;
  // 初始化 DSCC 用户会话（UserAssets）。
  bool start_session = true;
  // 启动后先做一轮数据同步（尽力而为，超时继续用本地缓存）。
  bool sync_data = true;
};

struct CommandRuntime {
  explicit CommandRuntime(const AppContext& ctx)
      : bridge(ctx.bridge), backend(ctx.backend), casdoor(ctx.casdoor) {}

  bridge::DsccBridge& bridge;
  bridge::BackendClient& backend;
  bridge::CasdoorClient& casdoor;
  bridge::Session session;
};

// 加载会话并按需初始化 DSCC 用户会话。返回 0 表示就绪，否则为退出码。
int PrepareRuntime(CommandRuntime* runtime, const RuntimeOptions& options = RuntimeOptions());

// 守护进程 StatusReply.code -> 命令退出码（3 未登录/登录过期、4 权限、
// 5 未找到、7 状态非法，其余归一般错误）。
int ExitCodeForStatus(int status_code);

// 查询类调用的统一错误出口：失败则打印错误并把映射后的退出码写入 rc，
// 返回 false；成功返回 true。
bool CheckQueryStatus(const bridge::OpResult& status, int* rc);

// 登录态三态。只有"有没有会话文件"这一层是不够的：token 过期的会话在磁盘上
// 与正常会话长得一模一样，把它报成"已登录"就会出现 whoami/config show 说已登录、
// 业务命令说登录已过期的自相矛盾。
enum class LoginState {
  kLoggedOut,  // 没有会话
  kActive,     // 会话有效
  kExpired,    // 有会话，但 access_token 的 exp 已过
};
LoginState CurrentLoginState();

int RequireLoggedIn();
// 是否存在会话（不判断是否过期）。需要区分过期时用 CurrentLoginState()。
bool IsLoggedIn();
std::string GetCurrentUser();

// 解析用户显示名：当前用户 -> 会话中的名字；其他用户 -> SDK 本地缓存。
std::string ResolveDisplayName(const CommandRuntime& runtime, const QString& auth_user_id);

// 按 安全域编号 查找安全域；失败时打印错误并设置 rc。
std::optional<dscc::DomainInfo> ResolveDomain(const CommandRuntime& runtime,
                                              const std::string& identifier, int& rc);

struct CommandGroup {
  const char* name;
  int (*handler)(const std::string&, const CommandOptions&);
};

template <std::size_t N, typename PrintHelpFn>
int DispatchCommandGroup(const std::string& command_group, const std::string& action,
                         const CommandOptions& options, const CommandGroup (&groups)[N],
                         PrintHelpFn&& print_help) {
  for (const auto& group : groups) {
    if (command_group == group.name) {
      return group.handler(action, options);
    }
  }

  output::PrintError("未知命令组: " + command_group);
  print_help();
  // 敲错命令组返回的是通用错误码 1，与真实故障同码，所以必须显式标记，
  // 否则 main() 会把它当成一次失败的命令报上去。
  telemetry::MarkUserInputError();
  return kGeneralErrorCode;
}

}  // namespace cli_support

#endif  // DATASAFEBOX_CMD_CLI_SRC_CLI_COMMAND_SUPPORT_H_
