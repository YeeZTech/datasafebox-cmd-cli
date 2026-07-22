#ifndef DATASAFEBOX_CMD_CLI_SRC_WEB_JOB_REGISTRY_H_
#define DATASAFEBOX_CMD_CLI_SRC_WEB_JOB_REGISTRY_H_

#include <QString>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "cli/sdk_facade.h"

// 长耗时文件操作（导入/导出/加密）的后台作业。
//
// 为什么不直接把 gRPC 进度流当成 HTTP 响应体回给浏览器：导入是**已经在往实例里
// 写数据**的操作，若把它绑在一条 HTTP 连接上，用户刷新页面或网络抖动就会中断
// 一次写入到一半的导入。这里改为：POST 启动作业立即返回 jobId，实际工作在后台
// 线程跑完；浏览器另开一条 SSE 订阅进度，断开重连都不影响作业本身。
namespace web {

struct JobSnapshot {
  std::string id;
  uint64_t processed = 0;
  uint64_t total = 0;  // 0 表示未知
  bool finished = false;
  bool ok = false;
  int code = 0;
  QString message;
};

class JobRegistry {
 public:
  static JobRegistry& Instance();

  // 以 ProgressFn 回调驱动的工作体。返回最终结果。
  using Work = std::function<bridge::OpResult(const bridge::DsccBridge::ProgressFn&)>;

  // 启动一个后台作业，立即返回 jobId。
  std::string Start(Work work);

  // 取作业快照；id 不存在返回 false。
  bool Get(const std::string& id, JobSnapshot* out) const;

 private:
  struct Job;

  mutable std::mutex mutex_;
  std::map<std::string, std::shared_ptr<Job>> jobs_;
  uint64_t next_id_ = 1;
};

}  // namespace web

#endif  // DATASAFEBOX_CMD_CLI_SRC_WEB_JOB_REGISTRY_H_
