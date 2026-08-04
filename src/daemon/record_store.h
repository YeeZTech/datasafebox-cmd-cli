#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_RECORD_STORE_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_RECORD_STORE_H_

#include <QSqlDatabase>
#include <QString>
#include <cstdint>
#include <mutex>
#include <vector>

// 加密与传输的**本地操作记录**。
//
// 为什么单开一个库，而不是写进 CoreLib 的 domain.db：
//   domain.db 是服务端同步态（安全域/实例/审核/消息），有自己的 schema 版本、
//   WCDB 加密凭据与同步语义；往里面塞纯本地的操作流水，会让"本地记录"随着一次
//   服务端同步或 schema 迁移一起变化，也让 CoreLib 的迁移逻辑要照顾我们的表。
//
// 为什么放在守护进程而不是 dvwebd：
//   dvwebd 以 dvweb 用户 + ProtectSystem=strict 运行，写不进 app_paths::DataRoot()；
//   而写入点（加密收尾、传输收尾）本来就在守护进程里。
//
// 库文件：<data_root>/records.db（按环境隔离，随数据根走）。
// 所有记录都带 user_id：守护进程是单一全局会话，但换账号登录后不该看到上一个人的流水。
namespace daemon_rt {

struct EncryptRecord {
  int64_t id = 0;
  QString user_id;
  QString domain_code;
  QString src_path;
  QString dst_path;
  uint64_t size = 0;
  int64_t created_at = 0;  // epoch 秒
  bool ok = false;
  QString error;
};

struct TransferRecord {
  int64_t id = 0;
  QString user_id;
  QString transfer_id;  // 发送端为守护进程分配的 ID；接收端为空
  int direction = 0;    // 1 发送，2 接收
  QString file_path;
  QString file_name;
  uint64_t size = 0;
  uint64_t bytes = 0;  // 实际传输字节数
  QString room_code;
  QString domain_code;
  QString instance_code;
  int64_t started_at = 0;   // epoch 秒
  int64_t finished_at = 0;  // epoch 秒，0 = 未结束
  int status = 0;           // 0 进行中，1 成功，2 失败，3 已取消
  QString error;
};

constexpr int kTransferDirectionSend = 1;
constexpr int kTransferDirectionRecv = 2;

constexpr int kTransferStatusRunning = 0;
constexpr int kTransferStatusOk = 1;
constexpr int kTransferStatusFailed = 2;
constexpr int kTransferStatusCanceled = 3;

// 线程安全：写入点在 gRPC 线程与传输工作线程上，读取点在另一些 gRPC 线程上，
// 全部经同一把锁串行化。SQLite 本身也不喜欢跨线程共享连接。
class RecordStore {
 public:
  static RecordStore& Instance();

  // 打开/创建库并建表。重复调用是幂等的。失败只记日志不抛错——记录功能不可用
  // 不该让加密或传输本身失败。
  bool Open(QString* error = nullptr);

  // 加密记录：一次加密结束时写入（无论成败）。
  void AddEncryptRecord(const EncryptRecord& record);
  std::vector<EncryptRecord> ListEncryptRecords(const QString& user_id, const QString& domain_code,
                                                int limit) const;

  // 传输记录：开始时 Upsert 一条 running，收尾时用同一个 transfer_id 更新。
  // 接收端（dv transfer recv）没有 transfer_id，直接 Add 一条终态。
  void UpsertTransferRecord(const TransferRecord& record);
  std::vector<TransferRecord> ListTransferRecords(const QString& user_id, int limit) const;
  bool DeleteTransferRecord(const QString& user_id, int64_t id);

 private:
  RecordStore() = default;

  // QSqlDatabase 连接是线程亲和的：一条连接只能被创建它的那个线程使用，跨线程
  // 调用会报 "database not open"（哪怕外面已经用 mutex_ 序列化，那解决的是并发，
  // 不是亲和性）。调用方横跨 BridgeExecutor 的桥接线程与 gRPC 线程池的任意工作
  // 线程，因此按"当前线程"惰性开一条独立连接，都指向同一个 records.db 文件；
  // WAL 模式下多连接共享一个库文件是安全的。
  QSqlDatabase ConnectionForCurrentThread(QString* error) const;

  mutable std::mutex mutex_;
  bool opened_ = false;
  QString db_path_;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_RECORD_STORE_H_
