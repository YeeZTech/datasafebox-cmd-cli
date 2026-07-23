// 加密文件传输的发送端 —— 仅用于测试，不随包安装。
//
// 生产路径上的发送端是数据安全柜控制台（Qt），本机没有 Qt 构建环境，无法用它
// 做联调。这个二进制把 SDK 的 FileTransfer::SendFile 直接暴露出来，从而可以在
// 一台机器上跑通 发送 -> 取件 的完整链路：
//
//   ./bin/transfer_e2e --server http://127.0.0.1:8080 -f /tmp/big.sealed
//   ./bin/dv transfer recv <取件码> -o /tmp/out --server http://127.0.0.1:8080
//
// --selftest 只做不依赖网络的契约校验（CRC-32 必须与 file-transfer-go 前端
// 的实现逐位一致），作为 ctest 用例常驻。

#include <QCoreApplication>
#include <cstring>
#include <iostream>
#include <string>

#include "dscc/transfer/crc32.h"
#include "dscc/transfer/file_transfer.h"

namespace {

int Fail(const std::string& message) {
  std::cerr << "FAIL: " << message << std::endl;
  return 1;
}

// 校验和必须与前端 calculateChecksum() 的输出完全一致，否则每个块都会被判为
// 损坏。"123456789" 的 CRC-32 (IEEE) 是标准检验值 0xCBF43926。
int SelfTest() {
  struct Vector {
    const char* input;
    const char* expected;
  };
  const Vector vectors[] = {
      {"123456789", "cbf43926"},
      {"", "00000000"},
      {"a", "e8b7be43"},
      {"The quick brown fox jumps over the lazy dog", "414fa339"},
  };

  for (const Vector& v : vectors) {
    const std::string actual = dscc::transfer::Crc32Hex(v.input, std::strlen(v.input));
    if (actual != v.expected) {
      return Fail(std::string("Crc32Hex(\"") + v.input + "\") = " + actual + ", expected " +
                  v.expected);
    }
    if (actual.size() != 8) {
      return Fail("Crc32Hex must always return 8 hex digits");
    }
  }

  // 分块大小是协议常量，改了就与 Web 端互不相容（接收端按它推算块偏移）。
  if (dscc::transfer::kChunkSize != 256 * 1024) {
    return Fail("kChunkSize must stay at 256 KiB for wire compatibility");
  }
  if (std::string(dscc::transfer::kDataChannelLabel) != "shared-channel") {
    return Fail("DataChannel label must stay \"shared-channel\"");
  }
  if (std::string(dscc::transfer::kFileChannel) != "file-transfer") {
    return Fail("file channel tag must stay \"file-transfer\"");
  }

  std::cout << "transfer_e2e --selftest: OK" << std::endl;
  return 0;
}

void PrintUsage() {
  std::cerr << "用法:" << std::endl;
  std::cerr << "  transfer_e2e --selftest" << std::endl;
  std::cerr << "  transfer_e2e --server <信令地址> -f <文件> [--insecure]" << std::endl;
}

}  // namespace

int main(int argc, char* argv[]) {
  QCoreApplication app(argc, argv);

  std::string server;
  std::string file;
  bool insecure = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--selftest") {
      return SelfTest();
    }
    if (arg == "--insecure") {
      insecure = true;
    } else if ((arg == "--server" || arg == "-s") && i + 1 < argc) {
      server = argv[++i];
    } else if ((arg == "-f" || arg == "--file") && i + 1 < argc) {
      file = argv[++i];
    } else {
      PrintUsage();
      return 2;
    }
  }

  if (server.empty() || file.empty()) {
    PrintUsage();
    return 2;
  }

  dscc::transfer::Config config;
  config.signaling_url = server;
  config.tls_insecure = insecure;

  int last_percent = -1;
  dscc::transfer::Callbacks callbacks;
  callbacks.on_room_code = [](const std::string& code) {
    // 取件端要靠这一行拿到码，保持格式稳定以便脚本解析。
    std::cout << "ROOM_CODE=" << code << std::endl << std::flush;
  };
  callbacks.on_stage = [](dscc::transfer::Stage stage) {
    std::cerr << dscc::transfer::StageText(stage) << "..." << std::endl;
  };
  callbacks.on_progress = [&last_percent](std::uint64_t processed, std::uint64_t total) {
    if (total == 0) {
      return;
    }
    const int percent = static_cast<int>((processed * 100) / total);
    if (percent != last_percent) {
      last_percent = percent;
      std::cerr << "\r进度: " << percent << "%" << std::flush;
    }
  };

  dscc::transfer::FileTransfer transfer(config);
  const dscc::transfer::Result result = transfer.SendFile(file, callbacks);
  if (last_percent >= 0) {
    std::cerr << std::endl;
  }
  if (!result.ok) {
    return Fail(result.error);
  }
  std::cout << "SENT bytes=" << result.bytes << std::endl;
  return 0;
}
