#include "web/stream_gate.h"

#include <atomic>

namespace web {
namespace {

std::atomic<int>& ActiveCounter() {
  static std::atomic<int> counter{0};
  return counter;
}

std::atomic<bool>& ShutdownFlag() {
  static std::atomic<bool> flag{false};
  return flag;
}

}  // namespace

std::shared_ptr<void> StreamGate::TryAcquire() {
  // 关停期间不再接纳新的长连接：放进来的那条马上就要被关停标志赶走，
  // 不如直接拒绝，省得客户端误以为订阅成功。
  if (ShutdownFlag().load(std::memory_order_acquire)) {
    return nullptr;
  }
  // CAS 循环而不是先自增再回退：后者在临界点上会让并发申请方互相看到超限的
  // 瞬时值，从而在名额其实够用时误拒。
  int current = ActiveCounter().load(std::memory_order_relaxed);
  while (true) {
    if (current >= kMaxConcurrentStreams) {
      return nullptr;
    }
    if (ActiveCounter().compare_exchange_weak(current, current + 1, std::memory_order_acq_rel,
                                              std::memory_order_relaxed)) {
      break;
    }
  }
  // 自定义删除器的 shared_ptr<void>：指针本身不指向任何对象，只借它的析构时机
  // 归还名额。传 this 之外的任意非空值即可，用 &ActiveCounter() 以免有人误解引用。
  return std::shared_ptr<void>(static_cast<void*>(&ActiveCounter()), [](void*) {
    ActiveCounter().fetch_sub(1, std::memory_order_acq_rel);
  });
}

int StreamGate::ActiveStreams() { return ActiveCounter().load(std::memory_order_relaxed); }

void StreamGate::BeginShutdown() { ShutdownFlag().store(true, std::memory_order_release); }

bool StreamGate::IsShuttingDown() { return ShutdownFlag().load(std::memory_order_acquire); }

}  // namespace web
