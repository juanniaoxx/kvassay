#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "kvcore/base/status.hpp"
#include "kvcore/net/event_loop.hpp"

namespace kvcore::net {

/// 监听套接字：accept4 出来的 fd 直接是 O_NONBLOCK + FD_CLOEXEC。
class Acceptor {
public:
    using NewConnection = std::function<void(int fd)>;

    Acceptor(EventLoop& loop, std::string host, std::uint16_t port);
    ~Acceptor();
    Acceptor(const Acceptor&) = delete;
    Acceptor& operator=(const Acceptor&) = delete;

    Status listen(int backlog = 128);
    void start(NewConnection on_new);
    void stop() noexcept;

    /// 绑定到端口 0 后可读回内核实际分配的端口。
    [[nodiscard]] std::uint16_t local_port() const noexcept {
        return port_;
    }

private:
    void on_acceptable();

    EventLoop& loop_;
    const std::string host_;
    std::uint16_t port_;
    int listen_fd_ = -1;
    NewConnection on_new_;
};

}  // namespace kvcore::net
