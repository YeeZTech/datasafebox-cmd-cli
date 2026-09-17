#include <QCoreApplication>
#include <QStringList>

#include "cli/app_context.h"
#include "cli/command_parser.h"
#include "cli/command_support.h"
#include "telemetry/sentry_client.h"

namespace {

// 哪次失败值得变成 Sentry Issue。
//
// 退出码在这里已经不作数了。曾经的做法是"非零码除了 3 和显式标记外都上报"，但
// CLI 的退出码 1/4/5/7/8 全是用户的正常处境——漏参数、找不到安全域、权限不够、
// 状态不对——于是 "请提供所属安全域 (-d 或 --domain)"、"未找到用户: alice" 这类
// 都进了 Issues 列表，每条还各发一封邮件。
//
// 现在的判据：凡是走到 output::PrintError 的失败，都已经把原因讲给用户了，命令行
// 侧自己能处理，不需要再告警；只有命令层显式标记过"这是程序自己的问题"才上报。
// 进程真崩了不走这条路——sentry-native 的 inproc handler 直接抓 SIGSEGV/SIGABRT
// 那几个信号，与退出码无关。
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
