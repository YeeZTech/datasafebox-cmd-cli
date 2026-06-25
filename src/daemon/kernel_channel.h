#ifndef DATASAFEBOX_CMD_CLI_SRC_DAEMON_KERNEL_CHANNEL_H_
#define DATASAFEBOX_CMD_CLI_SRC_DAEMON_KERNEL_CHANNEL_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

struct nl_sock;

namespace daemon_rt {

// One kernel interception event received over the generic-netlink "events"
// multicast group (decoded from the trammel_genl.h attributes). Mirrors the
// kernel struct trammel_event_ctx.
struct TrammelEvent {
  int type = 0;  // enum trammel_event_type
  uint32_t pid = 0;
  uint32_t tgid = 0;
  int domain_id = -1;
  bool is_read = false;
  uint64_t timestamp = 0;  // ns
  std::string exec_path;
  std::string file_path;
};

// Event face of the kernel channel. The control face (ioctl: AddDomain /
// whitelist ...) stays in the SDK's TrammelClient, driven by UserAssets
// instance ops; this class only joins the netlink multicast group and forwards
// decoded events, plus a maintenance Unpin() passthrough.
class KernelChannel {
 public:
  using EventCallback = std::function<void(const TrammelEvent&)>;

  KernelChannel() = default;
  ~KernelChannel();

  KernelChannel(const KernelChannel&) = delete;
  KernelChannel& operator=(const KernelChannel&) = delete;

  // Set before Open(). Invoked from the receive thread for each event.
  void SetEventCallback(EventCallback cb) { on_event_ = std::move(cb); }

  // Resolves the "trammel" family + "events" group, joins it and starts the
  // receive thread. Returns false with *error when the family/group is absent
  // (kernel module not loaded) — the daemon treats this as best-effort and
  // keeps serving RPCs.
  bool Open(std::string* error);
  void Close();
  bool IsOpen() const { return running_.load(); }

  // Authorize rmmod by releasing the kernel self-pin (delegates to the SDK
  // TrammelClient control plane). Returns false with *error on failure.
  bool Unpin(std::string* error);

  // Internal: invoked by the libnl callback.
  void Dispatch(const TrammelEvent& ev) const;

 private:
  void EventLoop();

  struct nl_sock* sk_ = nullptr;
  std::thread rx_thread_;
  std::atomic<bool> running_{false};
  EventCallback on_event_;
};

}  // namespace daemon_rt

#endif  // DATASAFEBOX_CMD_CLI_SRC_DAEMON_KERNEL_CHANNEL_H_
