#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_ARGV_WHITELIST_INPUT_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_ARGV_WHITELIST_INPUT_H_

#include <QList>
#include <QString>
#include <string>
#include <vector>

#ifdef DVAGENT_DAEMON_BUILD
#include "dscc/core/interface/user_assets.h"
#else
#include "cli/sdk_facade.h"
#endif

// 把用户写的一条命令行变成可提交的细粒度白名单规格。
//
// CLI (`dv instance add-whitelist ... -- <程序> <参数...>`) 与 Web 网关
// (`POST /api/instances/:code/whitelist` 的 argv 字段) 共用这里的一份规则，
// 否则两条入口迟早会在"哪个参数算文件""什么样的命令行算合法"上分叉。
//
// 与 utils::ValidateDomainName 同样是瘦客户端的前置副本：权威规则在 CoreLib 的
// dscc::ValidateArgvWhitelistSpec，由 dvagentd 强制执行。这里提前挡一道，是为了
// 在用户敲错时给出说明"下一步怎么办"的中文报错，而不是一个 ioctl 层的 errno。
namespace bridge {

// 与内核 trammel_dev.h 一致，权威副本在 CoreLib 的 argv_whitelist.cpp。
constexpr int kMaxArgvCount = 64;            // TRAMMEL_MAX_ARGV_COUNT
constexpr int kMaxArgvBytes = 4096;          // TRAMMEL_MAX_ARGV_BYTES
constexpr int kMaxArgvFileRefs = 8;          // TRAMMEL_MAX_ARG_FILE_REFS
constexpr int kMaxApplyFileNameBytes = 255;  // 后端 file_name VARCHAR(255)

struct ArgvWhitelistInput {
  // argv[0] 起的完整命令行，与进程实际传的一致。
  std::vector<std::string> argv;
  // true 走内核的 PREFIX 匹配：前面这些参数必须一致，进程可以再追加。
  bool allow_extra_args = false;
  // 显式声明/取消声明"这个下标是文件，按内容锁定"。未声明的走自动识别。
  std::vector<int> file_indexes;
  std::vector<int> no_file_indexes;
  // 可执行文件路径。留空则由 argv[0] 推导（含 PATH 查找 + 解符号链接）。
  std::string exec_path_override;
};

struct ArgvWhitelistParse {
  bool ok = false;
  dscc::ArgvWhitelistSpec spec;
  // 规范化后的真实可执行文件路径，即内核 d_path(exe_file) 看到的那个。
  std::string exec_path;
  // 面向用户的中文错误，ok 为 false 时非空。
  std::string error;
  // 自动识别为文件的下标（用户没点名，提交时回显出来让人核对）。
  QList<int> auto_detected_file_indexes;
  // 看着像文件、但因为是相对路径而没能锁定的下标。内核侧没有调用方的工作
  // 目录，这种参数无法可靠解析，只能提示用户改成绝对路径重写命令行。
  QList<int> relative_path_indexes;
};

// 解析并校验。失败时 error 已是可直接打印的中文。
ArgvWhitelistParse BuildArgvWhitelistSpec(const ArgvWhitelistInput& input);

// argv[0] -> 真实可执行文件路径：带 '/' 的按路径解，否则按 PATH 查找，
// 最后统一解符号链接（/usr/bin/python3 -> /usr/bin/python3.8）。
std::string ResolveExecutablePath(const std::string& program);

// 展示用：渲染成一行命令行（POSIX shell 引用），与审核人在控制台看到的一致。
QString FormatCommandLine(const dscc::ArgvWhitelistSpec& spec);
QString ShellQuoteArgument(const QString& argument);

// 命令行那一条申请文件的 file_name 形如 "argv[exact]: /usr/bin/python3 ..."。
// 后端只存得下这一个字符串，所以列表/详情里要把它认出来，按命令行而不是按
// 文件名展示。不是这种行时返回 false。权威渲染在 CoreLib 的
// dscc::FormatArgvWhitelistDisplay，此处是与之配套的瘦客户端解析。
bool ParseArgvDisplay(const QString& file_name, QString* cmdline, int* match_mode);

// 匹配模式的中文说明，用于列表与详情。
QString MatchModeText(int match_mode);

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_ARGV_WHITELIST_INPUT_H_
