#include "events_commands.h"

#include <cstdlib>
#include <iostream>

#include "cli/command_support.h"
#include "cli/sdk_facade.h"
#include "utils/table_printer.h"

namespace events_commands {
namespace {

const char* EventTypeText(int type) {
  switch (type) {
    case 0:
      return "域内文件读写被拒";
    case 1:
      return "数据外泄被拒";
    case 2:
      return "网络访问被拒";
    case 3:
      return "IPC被拒";
    case 4:
      return "ptrace被拒";
    default:
      return "未知事件";
  }
}

}  // namespace

int Execute(const std::string& action, const CommandOptions& options) {
  (void)action;
  if (options.help) {
    PrintHelp();
    return 0;
  }

  int domain_filter = 0;
  const std::string domain = options.GetOption("domain", "");
  if (!domain.empty()) {
    domain_filter = std::atoi(domain.c_str());
  }

  const auto ctx = cli_support::AppContext::Default();
  std::cout << std::endl;
  std::cout << "正在订阅内核拦截事件流" << (domain_filter > 0 ? "（域 " + domain + "）" : "")
            << " (Ctrl-C 退出)..." << std::endl;

  QString error;
  const bool ok = ctx.bridge.StreamEvents(
      domain_filter,
      [](const bridge::EventInfo& e) -> bool {
        // 心跳帧只用于保活，不是一次真实拦截，打出来会污染事件流。
        if (e.heartbeat) {
          return true;
        }
        std::cout << "[" << cli_support::ToStd(bridge::FormatTimestamp(e.timestamp / 1000000ULL))
                  << "] " << EventTypeText(e.type) << " pid=" << e.pid << " 域ID=" << e.domain_id;
        if (!e.exec_path.isEmpty()) {
          std::cout << " 进程=" << cli_support::ToStd(e.exec_path);
        }
        if (!e.file_path.isEmpty()) {
          std::cout << " 文件=" << cli_support::ToStd(e.file_path);
        }
        std::cout << std::endl;
        return true;  // keep streaming until interrupted
      },
      &error);

  if (!ok) {
    output::PrintError("事件流中断: " + cli_support::ToStd(error));
    return cli_support::kGeneralErrorCode;
  }
  return 0;
}

void PrintHelp() {
  std::cout << "实时内核拦截事件 (dv events)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv events [--domain <域ID>]" << std::endl;
  std::cout << std::endl;
  std::cout << "说明:" << std::endl;
  std::cout << "  订阅守护进程转发的内核 LSM 拦截事件（外泄/网络/IPC/ptrace 等），实时打印。"
            << std::endl;
  std::cout << "  即使绕过 dv 直接用原生命令访问域数据被拦截，也会在此显示。" << std::endl;
}

}  // namespace events_commands
