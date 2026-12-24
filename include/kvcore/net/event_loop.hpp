#pragma once

#include <cstdint>
#include <functional>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "kvcore/base/status.hpp"

namespace kvcore::net {

/// epoll ET 驱动的事件循环：IO 回调 + 一次性定时任务。
class EventLoop {
public:
    using EventCallback = std::function<void(std::uint32_t events)>;
    using Task = std::function<void()>;

    EventLoop();
    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    Status add(int fd, std::uint32_t events, EventCallback callback);
    Status modify(int fd, std::uint32_t events);
    void remove(int fd) noexcept;

    /// 注册一次性定时任务，返回可取消的 id。
    std::uint64_t run_after(std::int64_t delay_ms, Task task);
    void cancel(std::uint64_t timer_id) noexcept;

    void run();
    void stop() noexcept;

private:
    struct Timer {
        std::int64_t deadline_ms;
        std::uint64_t id;
        Task task;
    };

    struct LaterFirst {
        bool operator()(const Timer& lhs, const Timer& rhs) const noexcept {
            return lhs.deadline_ms > rhs.deadline_ms;
        }
    };

    int poll_once(std::int64_t timeout_ms);
    void run_expired_timers();

    int epoll_fd_ = -1;
    bool running_ = false;
    std::uint64_t next_timer_id_ = 1;
    std::unordered_map<int, EventCallback> callbacks_;
    std::priority_queue<Timer, std::vector<Timer>, LaterFirst> timers_;
    std::unordered_set<std::uint64_t> cancelled_timers_;
    int wakeup_fd_ = -1;
};

}  // namespace kvcore::net
