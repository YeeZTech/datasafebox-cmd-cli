#include <QCoreApplication>
#include <QStringList>

#include "cli/app_context.h"
#include "cli/command_parser.h"
#include "cli/command_support.h"
#include "telemetry/sentry_client.h"

namespace {

// 仅在命令非零退出且被显式标记为内部错误时上报 Sentry；普通参数/权限/状态等
// 用户侧错误不上报。进程崩溃由 sentry-native 的 inproc 信号处理器直接捕获。
bool ShouldReport(int exit_code) { return exit_code != 0 && telemetry::WasInternalError(); }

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
        {{QStringLiteral("exit_code"), result}}, {{QStringLiteral("exit_code"), result}},
        // 正文取自用户看到的那句报错，里面会插文件路径与编号；固定 fingerprint
        // 才不会每换一个参数就裂变出一条新 Issue。命令名已另作 command tag。
        QStringList{QStringLiteral("dv.cli"), QStringLiteral("internal")});
    // 完整 argv 刻意不上报：参数里会出现安全域名、实例编号、文件路径与取件码。
    // 命令本身已由 CommandRegistry::Dispatch 打成 command tag，定位足够了。
  }

  // UserAssets（执行引擎线程）必须在 QCoreApplication 析构前关停。
  cli_support::AppContext::ShutdownDefault();
  telemetry::Shutdown();
  return result;
}
