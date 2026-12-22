#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_EVENT_DISPATCHER_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_EVENT_DISPATCHER_H_

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <vector>

#include "daemon/instance_monitor.h"
#include "daemon/kernel_channel.h"
#include "dvagent.pb.h"

namespace daemon_rt {

// A single StreamEvents subscriber: a bounded blocking queue feeding one gRPC
// server-streaming handler. domain_filter == 0 means "all domains".
class EventSubscriber {
 public:
  explicit EventSubscriber(int domain_filter) : domain_filter_(domain_filter) {}

  int domain_filter() const { return domain_filter_; }

  void Push(const dvagent::v1::Event& ev);
  // Blocks up to timeout_ms for an event. Returns false on timeout or stop.
  bool WaitPop(dvagent::v1::Event* out, int timeout_ms);
  void Stop();

 private:
  static constexpr size_t kMaxQueued = 1024;
  const int domain_filter_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::queue<dvagent::v1::Event> queue_;
  bool stopped_ = false;
};

// Fans each kernel event out to the three destinations from the design:
//   (1) every active StreamEvents subscriber (dv streams),
//   (2) a notification sink (CoreLib message centre / server report; wired by
//       the daemon in a later phase),
//   (3) the InstanceMonitor (updates the owning instance's last-event state).
class EventDispatcher {
 public:
  void SetMonitor(InstanceMonitor* monitor) { monitor_ = monitor; }
  void SetNotifySink(std::function<void(const TrammelEvent&)> sink) {
    notify_sink_ = std::move(sink);
  }

  // Entry point registered with KernelChannel; called from its receive thread.
  void OnKernelEvent(const TrammelEvent& ev);

  std::shared_ptr<EventSubscriber> AddSubscriber(int domain_filter);
  void RemoveSubscriber(const std::shared_ptr<EventSubscriber>& sub);

  // CoreLib Soketi 推送 / 后台同步变更的订阅分发（供 StreamDataChanges）。
  class DataChangeSubscriber {
   public:
    void Push(const dvagent::v1::DataChangeEvent& ev);
    bool WaitPop(dvagent::v1::DataChangeEvent* out, int timeout_ms);
    void Stop();

   private:
    static constexpr size_t kMaxQueued = 256;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<dvagent::v1::DataChangeEvent> queue_;
    bool stopped_ = false;
  };

  void OnDataChange(const dvagent::v1::DataChangeEvent& ev);
  std::shared_ptr<DataChangeSubscriber> AddDataChangeSubscriber();
  void RemoveDataChangeSubscriber(const std::shared_ptr<DataChangeSubscriber>& sub);

 private:
  std::mutex subs_mutex_;
  std::vector<std::shared_ptr<EventSubscriber>> subscribers_;
  std::mutex data_change_subs_mutex_;
  std::vector<std::shared_ptr<DataChangeSubscriber>> data_change_subscribers_;
  InstanceMonitor* monitor_ = nullptr;
  std::function<void(const TrammelEvent&)> notify_sink_;
};

// TrammelEvent -> proto Event.
dvagent::v1::Event ToProtoEvent(const TrammelEvent& ev);

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_EVENT_DISPATCHER_H_
