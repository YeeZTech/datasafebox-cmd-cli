#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_FS_BROWSER_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_FS_BROWSER_H_

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// 服务端文件浏览：Web 端的"选择文件"选的是**本机**（守护进程所在主机）上的文件。
//
// 为什么在守护进程里做，而不是在 dvwebd 里 readdir：
//   1. dvwebd 以 dvweb 用户 + ProtectSystem=strict 运行（packaging/dvweb.service），
//      读不到 /root 与用户家目录——而待加密的数据、待导入的 .sealed 恰恰在那里；
//   2. EncryptFile / ImportFile / AddWhitelist 都按绝对路径工作，路径必须在**执行
//      这些操作的那个进程**的视角下解析，否则会出现"能选到但打不开"。
//
// 这里的函数全部是自由函数、不碰任何 CoreLib 状态，因此既可以在 gRPC 线程上直接
// 调用（不必进 BridgeExecutor 排队），也可以脱离守护进程单测。
namespace daemon_rt {
namespace fs_browser {

struct DirEntry {
  std::string name;
  std::string path;  // realpath 之后的绝对路径
  bool is_dir = false;
  bool is_symlink = false;
  uint64_t size = 0;
  uint64_t modified_at = 0;  // epoch 秒
  bool readable = false;
};

struct ListOptions {
  bool show_hidden = false;
  bool dirs_only = false;
  std::string name_filter;  // 后缀匹配（不区分大小写），空 = 不过滤；对目录不生效
};

struct DirListing {
  std::string path;    // 实际列出的规范路径
  std::string parent;  // 已在 / 时为空
  std::vector<DirEntry> entries;
  bool truncated = false;
};

struct BlockDevice {
  std::string path;  // /dev/sdb1
  std::string name;
  uint64_t size_bytes = 0;
  std::string fs_type;
  std::string label;
  std::string model;
  std::string mount_point;
  bool removable = false;
  bool eligible = false;
  std::string ineligible_reason;
};

// 单次返回的最大条目数。/nix/store 级别的目录若整个塞进一条 gRPC 消息，既撑爆
// 消息体也让浏览器卡死；超出即截断并置 truncated，由前端提示用户缩小范围。
inline constexpr size_t kMaxEntries = 2000;

// 把用户输入解析成绝对规范路径。对不存在的尾段回退到最长存在前缀再拼接，
// 因而"目标文件尚未创建"这类路径也能正确规范化。
std::string CanonicalizePath(const std::string& raw);

// 该路径是否属于**禁止浏览**的区域。判定必须发生在 realpath 之后：否则一条
// /tmp/x -> /root/.local/share/dv 的软链就能绕过。
//
// 拒绝的是守护进程自身的凭据与内核伪文件系统：
//   - app_paths::BaseDir()/DataRoot()：内含带活 access token 的 session.json 与
//     WCDB 加密库 domain.db。少了这条，"选个文件去加密/导入"就直接成了把守护进程
//     自己的凭据搬出去的原语。
//   - /proc /sys /dev /run：伪文件系统，size/mtime 无意义，遍历还可能阻塞。
//     块设备走 ListBlockDevices，不从这里出。
bool IsDeniedPath(const std::string& canonical_path);

// 该路径是否禁止写入/落盘（在 IsDeniedPath 基础上进一步封禁系统可执行与持久化目录，
// 如 /usr、/lib*、/bin、/sbin、/opt、/var/spool、/ 等）。
bool IsWriteDeniedPath(const std::string& canonical_path);

// 守护进程代收（StartReceive）未指定目录时的默认落盘目录（<HOME>/dv-downloads），
// 不存在时按 0700 自动创建，若目标已存在但为软链或非目录则返回空串。
std::string DefaultReceiveDir();

// 规范路径的文件名是否为合法 .sealed 文件（以 ".sealed" 结尾且基础名非空）。
bool IsSealedFileName(const std::string& canonical_path);

// 校验待读取的源文件：规范化路径、检查 IsDeniedPath、通过 O_RDONLY|O_NOFOLLOW|O_NONBLOCK
// 打开并校验 fstat(S_ISREG)，并通过 /proc/self/fd 复核真实内核路径。
bool ValidateRegularSourceFile(const std::string& raw_path, std::string* canonical_out,
                               int* error_code, std::string* error);

// 校验待写入的目标文件路径：规范化路径、检查 IsWriteDeniedPath、拒绝前导点隐藏文件、
// 并通过 lstat 拒绝覆盖任何已存在文件/软链/目录。
bool ValidateWriteTargetFile(const std::string& raw_path, std::string* canonical_out,
                             int* error_code, std::string* error);

// 列目录。失败时返回 false 并填 *error_code（4 权限/拒绝，5 不存在，1 其它）与
// *error。path 为空表示使用默认起点（守护进程的 HOME，退化时为 /）。
bool ListDirectory(const std::string& path, const ListOptions& options, DirListing* out,
                   int* error_code, std::string* error);

// 探测失败时返回空列表并填 error；未知元数据绝不作为空白盘放行。
// 枚举可作为 `dv instance create --disk` 目标的块设备（含不可用者，附中文原因）。
//
// occupied_by：设备路径 -> 占用它的安全域实例编号。已授权但尚未启动的实例的加密盘
// 要到 start 才初始化，lsblk 看不出它已经被占用；这类占用只存在于实例记录里，
// 这里的自由函数不碰 CoreLib，故由调用方（守护进程）枚举全部安全域下未被拒绝的
// 实例、按 disk_partition 建好这张表再传进来。
std::vector<BlockDevice> ListBlockDevices(
    const std::map<std::string, std::string>& occupied_by = {}, std::string* error = nullptr);

}  // namespace fs_browser
}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_FS_BROWSER_H_
