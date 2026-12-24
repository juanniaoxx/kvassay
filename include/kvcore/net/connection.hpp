#pragma once

#include <cstdint>
#include <functional>

#include "kvcore/net/buffer.hpp"
#include "kvcore/protocol/command.hpp"

namespace kvcore::net {

class EventLoop;

/// 一条 TCP 连接的读写状态机：读 → 解析 → 回调 → 写回。
class Connection {
public:
    using CommandCallback = std::function<void(Connection&, const Command&)>;
    using CloseCallback = std::function<void(int fd)>;

    Connection(EventLoop& loop, int fd, CommandCallback on_command, CloseCallback on_close = {});
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    [[nodiscard]] OutputBuffer& output() noexcept {
        return output_;
    }

    [[nodiscard]] bool closed() const noexcept {
        return closed_;
    }

    void close() noexcept;

private:
    void on_event(std::uint32_t events);
    void on_readable();
    void on_writable();
    void refresh_interest();

    EventLoop& loop_;
    const int fd_;
    InputBuffer input_;
    OutputBuffer output_;
    CommandCallback on_command_;
    CloseCallback on_close_;
    bool closed_ = false;
};

}  // namespace kvcore::net
