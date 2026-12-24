#include "kvcore/net/event_loop.hpp"

#include <sys/epoll.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <utility>

namespace kvcore::net {

EventLoop::EventLoop() : epoll_fd_(::epoll_create1(EPOLL_CLOEXEC)) {}

EventLoop::~EventLoop() {
  if (epoll_fd_ >= 0) {
    ::close(epoll_fd_);
  }
}

Status EventLoop::add(int fd, std::uint32_t events, EventCallback callback) {
  if (epoll_fd_ < 0) {
    return Status{StatusCode::kIoError, "epoll fd is not available"};
  }
  epoll_event ev{};
  ev.events = events;
  ev.data.fd = fd;
  if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &ev) != 0) {
    // EEXIST 说明调用方重复注册；其余都当 IO 错误。
    if (errno == EEXIST) {
      return Status{StatusCode::kInvalidArgument, "fd already registered"};
    }
    return Status{StatusCode::kIoError, "epoll_ctl(ADD) failed"};
  }
  callbacks_[fd] = std::move(callback);
  return Status::ok();
}

Status EventLoop::modify(int fd, std::uint32_t events) {
  if (epoll_fd_ < 0) {
    return Status{StatusCode::kIoError, "epoll fd is not available"};
  }
  epoll_event ev{};
  ev.events = events;
  ev.data.fd = fd;
  if (::epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &ev) != 0) {
    return Status{StatusCode::kIoError, "epoll_ctl(MOD) failed"};
  }
  return Status::ok();
}

void EventLoop::remove(int fd) noexcept {
  if (epoll_fd_ >= 0) {
    // fd 已被对端关掉时 DEL 会失败，这里只关心"从 epoll 里摘掉"，忽略错误。
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
  }
  callbacks_.erase(fd);
}

void EventLoop::run() {
  running_ = true;
  while (running_) {
    const int ready = poll_once(-1);
    if (ready < 0) {
      // EINTR 是信号打断，不是错误，继续等。
      if (errno == EINTR) {
        continue;
      }
      break;
    }
    // TODO(P2): 这里接 run_expired_timers()，cron 定时器到 P2 再做。
  }
}

void EventLoop::stop() noexcept {
  // P0 只置标志；真正唤醒阻塞中的 epoll_wait 需要 eventfd，留到 P2。
  running_ = false;
}

int EventLoop::poll_once(std::int64_t timeout_ms) {
  constexpr int kMaxEvents = 64;
  epoll_event events[kMaxEvents]{};
  const int n = ::epoll_wait(epoll_fd_, events, kMaxEvents, static_cast<int>(timeout_ms));
  if (n < 0) {
    return -1;
  }
  for (int i = 0; i < n; ++i) {
    const int fd = events[i].data.fd;
    const auto it = callbacks_.find(fd);
    if (it == callbacks_.end()) {
      continue;  // 回调里已经被 remove 掉
    }
    // 关键：先把 std::function 拷一份再调用。
    // 回调内部可能 remove(fd) 把自己从 map 里删掉，那样正在执行的 std::function 会被析构 -> UB。
    EventCallback callback = it->second;
    callback(events[i].events);
  }
  return n;
}

}  // namespace kvcore::net
