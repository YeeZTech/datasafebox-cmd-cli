#include <QCoreApplication>

#include "cli/app_context.h"
#include "cli/command_parser.h"
#include "cli/command_support.h"
#include "telemetry/sentry_client.h"

namespace {

// 哪次失败值得变成 Sentry Issue。
//
// 刻意排除两类"这不是故障，是用户的正常处境"：
//   敲错命令组或子命令。旧实现没排除，于是 project 21 里至今躺着一条
//   "[ERROR] 未知操作: whoam"。注意不能只看退出码——未知子命令返回 2，而未知
//   命令组返回的是通用错误码 1，与真实故障同码，所以由分发层显式标记。
//   kLoginRequiredErrorCode(3) 未登录/登录过期。这是提示用户去登录的常规路径。
// 其余非零码（1/4/5/7/8）都代表命令确实没能完成，值得看一眼。
bool ShouldReport(int exit_code) {
  return exit_code != 0 && exit_code != cli_support::kLoginRequiredErrorCode &&
         !telemetry::WasUserInputError();
}

}  // namespace

int main(int argc, char* argv[]) {
  // DSCC-SDK 基于 Qt 信号槽与线程事件循环，进程内必须存在 QCoreApplication；
  // 命令按需在内部用 QEventLoop 等待异步结果，无需运行全局事件循环。
  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("dv"));
  QCoreApplication::setOrganizationName(QStringLiteral("yeeztech"));

  // 放在 QCoreApplication 之后：上下文采集要读 applicationName，环境解析要读
  // config.ini。未配置 DSN 时这是纯 no-op，不产生任何网络行为。
  telemetry::Init(QStringLiteral("dv"));

  CommandParser parser(argc, argv);
  const int result = parser.Execute();

  if (ShouldReport(result)) {
    // 正文用用户真正看到的那句报错，而不是干巴巴的退出码——这样 Issue 标题
    // 就是可读的，同类失败也能正确聚合。
    const QString message = telemetry::LastErrorMessage();
    telemetry::CaptureError(
        QStringLiteral("dv.cli"),
        message.isEmpty() ? QStringLiteral("命令失败，退出码 %1").arg(result) : message,
        {{QStringLiteral("exit_code"), result}}, {{QStringLiteral("exit_code"), result}});
    // 完整 argv 刻意不上报：参数里会出现安全域名、实例编号、文件路径与取件码。
    // 命令本身已由 CommandRegistry::Dispatch 打成 command tag，定位足够了。
  }

  // UserAssets（执行引擎线程）必须在 QCoreApplication 析构前关停。
  cli_support::AppContext::ShutdownDefault();
  telemetry::Shutdown();
  return result;
}
