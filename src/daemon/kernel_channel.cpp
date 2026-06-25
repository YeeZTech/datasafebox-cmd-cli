#include "daemon/kernel_channel.h"

#include <netlink/attr.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <netlink/handlers.h>
#include <netlink/msg.h>
#include <netlink/netlink.h>
#include <netlink/socket.h>
#include <poll.h>

#include "dscc/common/notification.h"
#include "dscc/core/kernel/trammel_client.h"
#include "trammel_lkm/trammel_genl.h"

namespace daemon_rt {
namespace {

int OnNlMsg(struct nl_msg* msg, void* arg) {
  auto* self = static_cast<KernelChannel*>(arg);
  struct nlmsghdr* nlh = nlmsg_hdr(msg);
  struct nlattr* tb[TRAMMEL_ATTR_MAX + 1] = {nullptr};

  if (genlmsg_parse(nlh, 0, tb, TRAMMEL_ATTR_MAX, nullptr) < 0) {
    return NL_SKIP;
  }

  TrammelEvent ev;
  if (tb[TRAMMEL_ATTR_TYPE]) ev.type = static_cast<int>(nla_get_u32(tb[TRAMMEL_ATTR_TYPE]));
  if (tb[TRAMMEL_ATTR_PID]) ev.pid = nla_get_u32(tb[TRAMMEL_ATTR_PID]);
  if (tb[TRAMMEL_ATTR_TGID]) ev.tgid = nla_get_u32(tb[TRAMMEL_ATTR_TGID]);
  if (tb[TRAMMEL_ATTR_DOMAIN_ID]) ev.domain_id = nla_get_s32(tb[TRAMMEL_ATTR_DOMAIN_ID]);
  if (tb[TRAMMEL_ATTR_IS_READ]) ev.is_read = nla_get_u8(tb[TRAMMEL_ATTR_IS_READ]) != 0;
  if (tb[TRAMMEL_ATTR_TIMESTAMP]) ev.timestamp = nla_get_u64(tb[TRAMMEL_ATTR_TIMESTAMP]);
  if (tb[TRAMMEL_ATTR_EXEC_PATH]) ev.exec_path = nla_get_string(tb[TRAMMEL_ATTR_EXEC_PATH]);
  if (tb[TRAMMEL_ATTR_FILE_PATH]) ev.file_path = nla_get_string(tb[TRAMMEL_ATTR_FILE_PATH]);

  self->Dispatch(ev);
  return NL_OK;
}

}  // namespace

KernelChannel::~KernelChannel() { Close(); }

void KernelChannel::Dispatch(const TrammelEvent& ev) const {
  if (on_event_) {
    on_event_(ev);
  }
}

bool KernelChannel::Open(std::string* error) {
  sk_ = nl_socket_alloc();
  if (sk_ == nullptr) {
    if (error) *error = "nl_socket_alloc failed";
    return false;
  }
  // Multicast events carry no per-receiver sequence numbers.
  nl_socket_disable_seq_check(sk_);
  nl_socket_modify_cb(sk_, NL_CB_VALID, NL_CB_CUSTOM, &OnNlMsg, this);

  if (genl_connect(sk_) != 0) {
    if (error) *error = "genl_connect failed";
    nl_socket_free(sk_);
    sk_ = nullptr;
    return false;
  }

  const int group = genl_ctrl_resolve_grp(sk_, TRAMMEL_GENL_NAME, TRAMMEL_MCGRP_EVENTS);
  if (group < 0) {
    if (error) *error = "trammel netlink family/group not found (kernel module loaded?)";
    nl_socket_free(sk_);
    sk_ = nullptr;
    return false;
  }
  if (nl_socket_add_membership(sk_, group) != 0) {
    if (error) *error = "nl_socket_add_membership failed";
    nl_socket_free(sk_);
    sk_ = nullptr;
    return false;
  }

  // Non-blocking so nl_recvmsgs_default never blocks past running_=false and
  // stalls Close()/join; the poll() in EventLoop drives readiness.
  nl_socket_set_nonblocking(sk_);

  running_.store(true);
  rx_thread_ = std::thread([this]() { EventLoop(); });
  return true;
}

void KernelChannel::EventLoop() {
  const int fd = nl_socket_get_fd(sk_);
  while (running_.load()) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    // Poll with a timeout so the thread can observe running_ going false
    // without needing to interrupt a blocking recv.
    const int r = poll(&pfd, 1, 500);
    if (r > 0 && (pfd.revents & POLLIN)) {
      nl_recvmsgs_default(sk_);
    }
  }
}

void KernelChannel::Close() {
  if (running_.exchange(false)) {
    if (rx_thread_.joinable()) {
      rx_thread_.join();
    }
  }
  if (sk_ != nullptr) {
    nl_socket_free(sk_);
    sk_ = nullptr;
  }
}

bool KernelChannel::Unpin(std::string* error) {
  dscc::Notification notif;
  const bool ok = dscc::kernel::GetTrammelClient().Unpin(notif);
  if (!ok && error) {
    *error = notif.DefaultText().toStdString();
  }
  return ok;
}

}  // namespace daemon_rt
