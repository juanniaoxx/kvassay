#include "kvcore/net/event_loop.hpp"

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <limits>
#include <utility>

namespace kvcore::net {

namespace {

std::int64_t steady_now_ms() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

}  // namespace

EventLoop::EventLoop()
    : epoll_fd_(::epoll_create1(EPOLL_CLOEXEC)),
      wakeup_fd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {
    if (epoll_fd_ < 0 || wakeup_fd_ < 0) {
        return;
    }
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.fd = wakeup_fd_;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, wakeup_fd_, &event) != 0) {
        ::close(wakeup_fd_);
        wakeup_fd_ = -1;
        return;
    }
    callbacks_[wakeup_fd_] = [this](std::uint32_t) {
        std::uint64_t value = 0;
        while (::read(wakeup_fd_, &value, sizeof(value)) > 0) {
        }
    };
}

EventLoop::~EventLoop() {
    callbacks_.clear();
    if (wakeup_fd_ >= 0) {
        ::close(wakeup_fd_);
    }
    if (epoll_fd_ >= 0) {
        ::close(epoll_fd_);
    }
}

Status EventLoop::add(int fd, std::uint32_t events, EventCallback callback) {
    if (epoll_fd_ < 0) {
        return Status{StatusCode::kIoError, "epoll fd is not available"};
    }
    epoll_event event{};
    event.events = events;
    event.data.fd = fd;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &event) != 0) {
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
    epoll_event event{};
    event.events = events;
    event.data.fd = fd;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &event) != 0) {
        return Status{StatusCode::kIoError, "epoll_ctl(MOD) failed"};
    }
    return Status::ok();
}

void EventLoop::remove(int fd) noexcept {
    if (epoll_fd_ >= 0) {
        // fd 已被对端关掉时 DEL 会失败，这里只关心从 epoll 里摘掉。
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
    }
    callbacks_.erase(fd);
}

std::uint64_t EventLoop::run_after(std::int64_t delay_ms, Task task) {
    const std::int64_t deadline = steady_now_ms() + (delay_ms > 0 ? delay_ms : 0);
    const std::uint64_t id = next_timer_id_++;
    timers_.push(Timer{deadline, id, std::move(task)});
    return id;
}

void EventLoop::cancel(std::uint64_t timer_id) noexcept {
    cancelled_timers_.insert(timer_id);
}

void EventLoop::run() {
    if (epoll_fd_ < 0) {
        return;
    }
    running_ = true;
    while (running_) {
        std::int64_t timeout_ms = -1;
        while (!timers_.empty() && cancelled_timers_.contains(timers_.top().id)) {
            timers_.pop();
        }
        if (!timers_.empty()) {
            const std::int64_t remaining = timers_.top().deadline_ms - steady_now_ms();
            timeout_ms = remaining > 0 ? remaining : 0;
            timeout_ms =
                std::min(timeout_ms, static_cast<std::int64_t>(std::numeric_limits<int>::max()));
        }

        const int ready = poll_once(timeout_ms);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        run_expired_timers();
    }
}

void EventLoop::stop() noexcept {
    running_ = false;
    if (wakeup_fd_ >= 0) {
        const std::uint64_t one = 1;
        const ssize_t ignored = ::write(wakeup_fd_, &one, sizeof(one));
        (void)ignored;
    }
}

int EventLoop::poll_once(std::int64_t timeout_ms) {
    constexpr int kMaxEvents = 64;
    epoll_event events[kMaxEvents]{};
    const int n = ::epoll_wait(epoll_fd_, events, kMaxEvents, static_cast<int>(timeout_ms));
    if (n <= 0) {
        return n;
    }
    for (int i = 0; i < n; ++i) {
        const int fd = events[i].data.fd;
        const auto it = callbacks_.find(fd);
        if (it == callbacks_.end()) {
            continue;  // 回调里已经被 remove 掉
        }
        // Copy first: the callback may erase the map entry that owns it.
        EventCallback callback = it->second;
        callback(events[i].events);
    }
    return n;
}

void EventLoop::run_expired_timers() {
    const std::int64_t now = steady_now_ms();
    while (!timers_.empty()) {
        const Timer& top = timers_.top();
        if (cancelled_timers_.contains(top.id)) {
            timers_.pop();
            continue;
        }
        if (top.deadline_ms > now) {
            break;
        }
        Timer timer = top;
        timers_.pop();
        if (timer.task) {
            timer.task();
        }
    }
}

}  // namespace kvcore::net
