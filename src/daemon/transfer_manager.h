#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_TRANSFER_MANAGER_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_TRANSFER_MANAGER_H_

#include <QString>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dscc {
namespace transfer {
class FileTransfer;
}  // namespace transfer
}  // namespace dscc

// 后台文件传输的所有者。
//
// 关键点：传输的生命周期属于**这个管理器**，不属于任何一次 RPC。
//   StartTransfer 立即返回 transfer_id 后就把传输交给一条后台线程；
//   WatchTransfer 只是挂上去看，可以反复挂载/断开——网关重启、浏览器关掉标签页，
//   传输照跑。取件码有效期 1 小时，对方随时可能来取，"没人在看"绝不是中止的理由。
//   中止只有一条路：显式 Cancel。
//
// 这替代了阶段一那版把传输绑在一次 gRPC 流上的廉价实现。
namespace daemon_rt {

struct TransferSnapshot {
  std::string id;
  QString file_path;
  QString file_name;
  QString room_code;
  QString domain_code;
  int stage = 0;  // 同 dvagent.v1.TransferProgress.Stage
  uint64_t processed = 0;
  uint64_t total = 0;
  bool finished = false;
  bool ok = false;
  bool canceled = false;
  QString error;
  int64_t started_at = 0;   // epoch 秒
  int64_t finished_at = 0;  // epoch 秒
  // 状态版本号。观察者据此判断"自上次看到之后有没有变化"，从而支持中途挂载。
  uint64_t version = 0;
};

class TransferManager {
 public:
  static TransferManager& Instance();

  // 启动一次发送。成功返回非空 transfer_id；失败填 *error 并返回空串。
  // user_id 用于流水归属：守护进程是单一全局会话，但换账号后不该看到别人的记录。
  std::string Start(const QString& file_path, const QString& domain_code, const QString& user_id,
                    const QString& signaling_url, bool tls_insecure, QString* error);

  // 挂载观察。on_update 每次状态变化时被调用（含挂载瞬间的当前状态）；返回 false
  // 即停止观察——**只是停止观察，不会中止传输**。传输结束后返回。
  // id 不存在返回 false。
  bool Watch(const std::string& id, const std::function<bool(const TransferSnapshot&)>& on_update);

  // 请求取消。id 不存在返回 false。
  bool Cancel(const std::string& id);

  // 当前仍在进行中的传输（不含已结束的）。
  std::vector<TransferSnapshot> ListActive() const;

  // 单次快照；id 不存在返回 false。
  bool Get(const std::string& id, TransferSnapshot* out) const;

  // 同时进行的发送上限。守护进程同时服务 dv 与 dvwebd，每个房间独占一个最长
  // 600s 的等待窗口，不设限会在信令服务侧攒下大量空房间。
  static constexpr int kMaxConcurrent = 4;
  // 已结束的传输在内存里保留多久（供收尾后仍挂着的观察者读到终态）。
  // 永久记录在 RecordStore 里，这里只是短期缓存。
  static constexpr int64_t kRetainFinishedSeconds = 10 * 60;

 private:
  struct Transfer;

  TransferManager() = default;

  // 调用方须持有 mutex_。
  void EvictLocked();

  mutable std::mutex mutex_;
  std::map<std::string, std::shared_ptr<Transfer>> transfers_;
  uint64_t next_id_ = 1;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_TRANSFER_MANAGER_H_
