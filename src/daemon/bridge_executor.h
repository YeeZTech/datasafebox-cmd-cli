#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_BRIDGE_EXECUTOR_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_BRIDGE_EXECUTOR_H_

#include <QMetaObject>
#include <QObject>
#include <QThread>
#include <type_traits>
#include <utility>

namespace daemon_rt {

// Pins all CoreLib access to one dedicated Qt thread. UserAssets and its WCDB
// connection are thread-affine, but gRPC dispatches handlers on varying pool
// threads; every bridge call is therefore marshalled onto this single thread
// (which also owns a running Qt event loop so the bridge's OpWaiter nested
// QEventLoop and UserAssets' queued signals are serviced). Callers additionally
// hold a process-wide op mutex before Run() so only one task is ever in flight,
// preventing re-entrancy while a nested event loop is active.
class BridgeExecutor {
 public:
  BridgeExecutor() {
    worker_.moveToThread(&thread_);
    thread_.start();
  }

  ~BridgeExecutor() {
    thread_.quit();
    thread_.wait();
  }

  BridgeExecutor(const BridgeExecutor&) = delete;
  BridgeExecutor& operator=(const BridgeExecutor&) = delete;

  // Runs fn synchronously on the bridge thread and returns its result. Must be
  // called from a thread other than the bridge thread (always true for gRPC
  // handlers).
  template <typename Fn>
  auto Run(Fn&& fn) -> decltype(fn()) {
    using R = decltype(fn());
    static_assert(!std::is_void<R>::value, "use RunVoid for void tasks");
    // BlockingQueuedConnection from the worker's own thread would deadlock;
    // gRPC handlers never run on the bridge thread, so this only guards misuse.
    Q_ASSERT(QThread::currentThread() != &thread_);
    R result{};
    QMetaObject::invokeMethod(
        &worker_, [&]() { result = fn(); }, Qt::BlockingQueuedConnection);
    return result;
  }

  // Variant for tasks with no return value (e.g. constructing the bridge).
  template <typename Fn>
  void RunVoid(Fn&& fn) {
    QMetaObject::invokeMethod(
        &worker_, [&]() { fn(); }, Qt::BlockingQueuedConnection);
  }

 private:
  QThread thread_;
  QObject worker_;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_BRIDGE_EXECUTOR_H_
