#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_JOB_REGISTRY_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_JOB_REGISTRY_H_

#include <QString>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "cli/sdk_facade.h"

// 长耗时文件操作（导入/导出/加密/传输发送）的后台作业。
//
// 为什么不直接把 gRPC 进度流当成 HTTP 响应体回给浏览器：导入是**已经在往实例里
// 写数据**的操作，若把它绑在一条 HTTP 连接上，用户刷新页面或网络抖动就会中断
// 一次写入到一半的导入。这里改为：POST 启动作业立即返回 jobId，实际工作在后台
// 线程跑完；浏览器另开一条 SSE 订阅进度，断开重连都不影响作业本身。
//
// 传输发送同理且更甚：取件码有效期 1 小时，关掉弹窗不该杀掉对方正要取的传输。
// 取消一律走显式的 Cancel(id)，绝不由"浏览器断开"推导。
namespace web {

// 传输阶段，取值同 dvagent.v1.TransferProgress.Stage。非传输作业恒为 0。
enum class JobStage {
  kCreatingRoom = 0,
  kWaitingPeer = 1,
  kConnecting = 2,
  kTransferring = 3,
  kFinished = 4,
};

// 阶段的中文展示。措辞与 `dv transfer recv` 侧的 dscc::transfer::StageText 对齐，
// 让两个入口对同一阶段说同样的话。
QString JobStageText(JobStage stage);

// 传输流水的状态文案（0 进行中 / 1 成功 / 2 失败 / 3 已取消），取值同
// daemon_rt::kTransferStatus*。
QString TransferStatusText(int status);

struct JobSnapshot {
  std::string id;
  uint64_t processed = 0;
  uint64_t total = 0;  // 0 表示未知
  bool finished = false;
  bool ok = false;
  int code = 0;
  QString message;
  // 以下仅传输作业填充。
  JobStage stage = JobStage::kCreatingRoom;
  QString room_code;
  QString file_name;
  // 加密作业在完成时填：守护进程实际落盘的路径（可能带 " (N)" 后缀）。
  QString result_path;
};

class JobRegistry {
 public:
  static JobRegistry& Instance();

  // 作业状态本体，定义在 .cpp 里；Handle 只持有指针，不需要完整类型。
  struct Job;

  // 工作体拿到的作业句柄：既用于上报状态，也用于查询是否已被请求取消。
  class Handle {
   public:
    explicit Handle(std::shared_ptr<Job> job) : job_(std::move(job)) {}

    void SetProgress(uint64_t processed, uint64_t total) const;
    void SetStage(JobStage stage) const;
    void SetRoomCode(const QString& room_code) const;
    void SetFileName(const QString& file_name) const;
    void SetResultPath(const QString& result_path) const;
    // 工作体需在循环里轮询它：为 true 时应尽快收尾并返回。
    bool CancelRequested() const;

   private:
    std::shared_ptr<Job> job_;
  };

  // 以 ProgressFn 回调驱动的工作体（导入/加密/导出）。
  using Work = std::function<bridge::OpResult(const bridge::DsccBridge::ProgressFn&)>;
  // 需要上报阶段/取件码或响应取消的工作体（传输发送）。
  using RichWork = std::function<bridge::OpResult(const Handle&)>;

  // 启动一个后台作业，立即返回 jobId。
  //
  // 返回空串表示未受理：在跑的作业已达 kMaxRunningJobs，或随机数源不可用。
  // 调用方必须区分这种情况并回报错误——把空 jobId 发给前端会让它去轮询一个
  // 永远不存在的作业。work 在未受理时不会被执行。
  std::string Start(Work work);
  std::string StartRich(RichWork work);

  // 取作业快照；id 不存在返回 false。
  bool Get(const std::string& id, JobSnapshot* out) const;

  // 请求取消。仅置位，实际中止由工作体轮询 CancelRequested() 完成。
  // id 不存在返回 false。
  bool Cancel(const std::string& id);

 private:
  // 已完成作业的保留时长与总量上限。网关是常驻进程，若只增不减，jobs_ 会随
  // 每一次加密/导入/传输无限增长——传输作业动辄存活十分钟，尤其明显。
  static constexpr int64_t kRetainFinishedSeconds = 30 * 60;
  static constexpr size_t kMaxJobs = 256;
  // 同时在跑的作业上限。每个作业占一条 detached 线程，未完成的作业又不可淘汰，
  // 因此这里必须有闸——否则创建接口就是一个无界的线程生成器。
  static constexpr size_t kMaxRunningJobs = 32;

  // 调用方须持有 mutex_。
  void EvictLocked();

  mutable std::mutex mutex_;
  std::map<std::string, std::shared_ptr<Job>> jobs_;
};

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_JOB_REGISTRY_H_
