#include <QCoreApplication>

#include "cli/app_context.h"
#include "cli/command_parser.h"

int main(int argc, char* argv[]) {
  // DSCC-SDK 基于 Qt 信号槽与线程事件循环，进程内必须存在 QCoreApplication；
  // 命令按需在内部用 QEventLoop 等待异步结果，无需运行全局事件循环。
  QCoreApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("dv"));
  QCoreApplication::setOrganizationName(QStringLiteral("yeeztech"));

  CommandParser parser(argc, argv);
  const int result = parser.Execute();

  // UserAssets（执行引擎线程）必须在 QCoreApplication 析构前关停。
  cli_support::AppContext::ShutdownDefault();
  return result;
}
