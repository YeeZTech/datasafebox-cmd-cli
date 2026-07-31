#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <cctype>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>

#include "cli/command.h"
#include "cli/command_support.h"
#include "cli/commands/instance/common.h"
#include "cli/commands/transfer/actions.h"
#include "cli/sdk_facade.h"
#include "config/cli_config.h"
#include "dscc/transfer/file_transfer.h"

namespace transfer_commands {
namespace {

using cli_support::ToQ;
using cli_support::ToStd;

// 进度回调来自 libdatachannel 的内部线程，与主线程的收尾输出会交错。
// 用一把锁把「写一行」串起来，避免终端上出现半截行。
std::mutex& ConsoleMutex() {
  static std::mutex mutex;
  return mutex;
}

std::string NormalizeRoomCode(const std::string& raw) {
  std::string code;
  for (char c : raw) {
    if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
      code.push_back(c);
    }
  }
  return code;
}

class ReceiveCommand : public cli_support::Command {
 public:
  const char* Name() const override { return "recv"; }
  const char* Summary() const override { return "凭取件码接收加密文件"; }
  int Run(const cli_support::AppContext& ctx, const CommandOptions& options) override;
  void PrintHelp() const override;
};

int ReceiveCommand::Run(const cli_support::AppContext& ctx, const CommandOptions& options) {
  const std::string room_code = NormalizeRoomCode(options.GetPositionalArg(0));
  if (room_code.empty()) {
    output::PrintError("请提供取件码（数据安全柜控制台加密文件后生成的 6 位码）");
    return cli_support::kUnknownActionErrorCode;
  }

  const std::string signaling_url = cli_config::CurrentProfile().transfer_signal_url;
  if (signaling_url.empty()) {
    output::PrintError("当前环境未配置文件传输信令服务");
    return cli_support::kInvalidStateErrorCode;
  }

  const std::string instance_id = options.GetOption("import");
  // Anchor the output dir to the caller's cwd. With --import the received file's
  // path is handed to dvagentd, whose cwd is "/"; a relative -o would otherwise
  // become unresolvable there and fail the import as "invalid file".
  const std::string output_dir =
      QDir(ToQ(options.GetOption("o",
                                 options.GetOption("output", QDir::currentPath().toStdString()))))
          .absolutePath()
          .toStdString();

  // --import 需要落到实例上，先把实例解出来并确认可用，免得文件收完了才发现
  // 实例没启动，白等一场传输。
  cli_support::CommandRuntime runtime(ctx);
  std::optional<dscc::InstanceInfo> instance;
  if (!instance_id.empty()) {
    int runtime_rc = cli_support::PrepareRuntime(&runtime);
    if (runtime_rc != 0) {
      return runtime_rc;
    }
    int rc = 0;
    instance = instance_commands::ResolveInstance(runtime, instance_id, rc);
    if (!instance.has_value()) {
      return rc;
    }
    if (!instance_commands::EnsureInstanceRunning(*instance, "导入文件")) {
      return cli_support::kInvalidStateErrorCode;
    }
  }

  dscc::transfer::Config config;
  config.signaling_url = signaling_url;

  dscc::transfer::Callbacks callbacks;
  int last_percent = -1;
  callbacks.on_stage = [](dscc::transfer::Stage stage) {
    if (stage == dscc::transfer::Stage::kFinished) {
      return;
    }
    std::lock_guard<std::mutex> lock(ConsoleMutex());
    std::cout << dscc::transfer::StageText(stage) << "..." << std::endl;
  };
  callbacks.on_file_begin = [](const dscc::transfer::FileMeta& meta) {
    std::lock_guard<std::mutex> lock(ConsoleMutex());
    std::cout << "文件: " << meta.name << " (" << meta.size << " 字节)" << std::endl;
  };
  callbacks.on_progress = [&last_percent](quint64 processed, quint64 total) {
    if (total == 0) {
      return;
    }
    const int percent = static_cast<int>((processed * 100) / total);
    std::lock_guard<std::mutex> lock(ConsoleMutex());
    if (percent != last_percent) {
      last_percent = percent;
      std::cout << "\r进度: " << percent << "%" << std::flush;
    }
  };

  dscc::transfer::FileTransfer transfer(config);
  const dscc::transfer::Result result = transfer.ReceiveFile(room_code, output_dir, callbacks);
  if (last_percent >= 0) {
    std::cout << std::endl;
  }

  // 回填接收端流水。取件全程在本进程内完成、不经守护进程，它无从知晓这次传输，
  // 只能由这里事后上报，否则「文件传输记录」里只会有发送、没有接收。
  // 尽力而为：记不上不影响文件已经收到的事实，也不改变退出码。
  //
  // 需要登录态；未登录时 runtime 尚未初始化（只有 --import 才会走 PrepareRuntime），
  // 此处直接调用即可——守护进程会以 code=3 拒绝，我们静默忽略。
  {
    const QFileInfo received(ToQ(result.file_path));
    runtime.bridge.RecordTransfer(
        ToQ(result.file_path), received.fileName(),
        static_cast<quint64>(std::max<qint64>(0, received.size())), ToQ(room_code),
        instance.has_value() ? instance->instance_code : QString(), result.ok, ToQ(result.error));
  }

  if (!result.ok) {
    output::PrintError(result.error);
    return cli_support::kGeneralErrorCode;
  }
  output::PrintSuccess("文件已接收: " + result.file_path);

  if (!instance.has_value()) {
    return 0;
  }

  // 接力到既有的导入流程：.sealed 会用安全域私钥解密后写入实例挂载目录。
  std::cout << std::endl;
  std::cout << "正在解密并导入文件..." << std::endl;
  int import_percent = -1;
  const bridge::OpResult import_result = runtime.bridge.ImportFileToInstance(
      instance->instance_code, ToQ(result.file_path),
      [&import_percent](quint64 processed, quint64 total) {
        if (total == 0) {
          return;
        }
        const int percent = static_cast<int>((processed * 100) / total);
        if (percent != import_percent) {
          import_percent = percent;
          std::cout << "\r进度: " << percent << "%" << std::flush;
        }
      });
  if (import_percent >= 0) {
    std::cout << std::endl;
  }
  if (!import_result.ok) {
    output::PrintError(ToStd(import_result.error));
    output::PrintInfo("接收到的文件保留在: " + result.file_path);
    return cli_support::kGeneralErrorCode;
  }

  output::PrintSuccess("文件已导入实例 \"" + ToStd(instance->instance_name) + "\"。");
  return 0;
}

void ReceiveCommand::PrintHelp() const {
  std::cout << "接收加密文件 (dv transfer recv)" << std::endl;
  std::cout << std::endl;
  std::cout << "用法: dv transfer recv <取件码> [-o <目录>] [--import <实例编号>]" << std::endl;
  std::cout << std::endl;
  std::cout << "选项:" << std::endl;
  std::cout << "  -o, --output <目录>   保存目录 (默认: 当前目录)" << std::endl;
  std::cout << "      --import <实例>   接收完成后立即导入该实例" << std::endl;
  std::cout << std::endl;
  std::cout << "说明: 取件码由数据安全柜控制台在「加密文件到此安全域」完成后生成，1 小时内有效，"
            << std::endl;
  std::cout << "      只能被取用一次。文件内容经 WebRTC 点对点直传，不经过服务器；同名文件不会"
            << std::endl;
  std::cout << "      被覆盖，会自动追加 (1)、(2) 等后缀。" << std::endl;
}

}  // namespace

std::unique_ptr<cli_support::Command> MakeReceiveCommand() {
  return std::make_unique<ReceiveCommand>();
}

}  // namespace transfer_commands
