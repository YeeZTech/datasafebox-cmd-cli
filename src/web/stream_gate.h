#ifndef WEB_STREAM_GATE_H_
#define WEB_STREAM_GATE_H_

#include <memory>

namespace web {

// SSE 长连接的准入与关停闸门。
//
// 为什么需要它：httplib 是"一个连接占一个线程"的模型，线程池大小默认是
// max(8, 核数-1)——四核机器上就是 8 个。而 SSE 是长连接，一个实例详情页就会挂
// 两条（运行态流 + 内核事件流），四个标签页即可把线程池吃干净，此后连
// /api/healthz 都排不上队，表现为"整个 dvwebd 卡死"。
//
// 因此这里做两件事：
//   1) 给长连接单独设一个上限，且必须**小于**线程池大小，保证任何时刻都有
//      余量留给普通请求——部署脚本的探活依赖这一点；
//   2) 提供一个进程级关停标志。httplib 的 Server::stop() 要 join 全部工作线程，
//      而阻塞在 gRPC 流读取上的线程不会自己醒来；SSE 处理器在每次心跳时查一下
//      这个标志即可主动收摊，把关停时间从"最长约 90 秒"压到一个心跳周期内。
class StreamGate {
 public:
  // 并发 SSE 上限。取值需明显小于 web_server.cpp 里设置的线程池大小，
  // 两者要一起调整。
  static constexpr int kMaxConcurrentStreams = 32;

  // 申请一个长连接名额。返回空指针表示已达上限，调用方应回 503 而不是硬挂上去。
  // 名额随返回值析构自动归还，因此把它捕获进 content provider 的 lambda 即可
  // ——lambda 销毁时（无论正常结束还是异常路径）名额都会还回来。
  static std::shared_ptr<void> TryAcquire();

  // 当前占用的长连接数，仅用于观测。
  static int ActiveStreams();

  // 置位关停标志。必须在 httplib::Server::stop() **之前**调用，否则工作线程
  // 仍然卡在流读取里，stop() 的 join 照样要等。
  static void BeginShutdown();

  static bool IsShuttingDown();
};

}  // namespace web

#endif  // WEB_STREAM_GATE_H_
