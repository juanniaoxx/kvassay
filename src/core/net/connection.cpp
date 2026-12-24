#include "kvcore/net/connection.hpp"

#include <sys/epoll.h>
#include <unistd.h>

#include <cstdint>
#include <utility>

#include "kvcore/net/event_loop.hpp"
#include "kvcore/protocol/decoder.hpp"

namespace kvcore::net {

Connection::Connection(EventLoop& loop, int fd, CommandCallback on_command, CloseCallback on_close)
    : loop_(loop), fd_(fd), on_command_(std::move(on_command)), on_close_(std::move(on_close)) {
    const Status status =
        loop_.add(fd_, EPOLLIN | EPOLLRDHUP | EPOLLET, [this](std::uint32_t events) {
            on_event(events);
        });
    if (status.is_error()) {
        closed_ = true;
        ::close(fd_);
    }
}

Connection::~Connection() {
    close();
}

void Connection::close() noexcept {
    if (closed_) {
        return;
    }
    closed_ = true;
    loop_.remove(fd_);
    ::close(fd_);
    if (on_close_) {
        on_close_(fd_);
    }
}

void Connection::refresh_interest() {
    std::uint32_t events = EPOLLIN | EPOLLRDHUP | EPOLLET;
    if (!output_.empty()) {
        events |= EPOLLOUT;
    }
    if (loop_.modify(fd_, events).is_error()) {
        close();
    }
}

void Connection::on_event(std::uint32_t events) {
    if (closed_) {
        return;
    }
    if ((events & EPOLLERR) != 0) {
        close();
        return;
    }
    if ((events & (EPOLLIN | EPOLLRDHUP)) != 0) {
        on_readable();
        if (closed_) {
            return;
        }
    }
    if ((events & EPOLLOUT) != 0) {
        on_writable();
        if (closed_) {
            return;
        }
    }
    if ((events & EPOLLHUP) != 0) {
        close();
    }
}

void Connection::on_readable() {
    const Status read_status = input_.read_from(fd_);
    if (read_status.is_error()) {
        close();
        return;
    }

    protocol::RespDecoder decoder;
    for (;;) {
        Command command;
        const protocol::DecodeResult result = decoder.next(input_, command);
        if (result == protocol::DecodeResult::kIncomplete) {
            break;
        }
        if (result == protocol::DecodeResult::kError) {
            output_.append("-ERR Protocol error\r\n");
            (void)output_.flush(fd_);
            close();
            return;
        }
        on_command_(*this, command);
        if (closed_) {
            return;
        }
    }

    if (input_.eof()) {
        (void)output_.flush(fd_);
        close();
        return;
    }

    if (!output_.empty()) {
        const Status write_status = output_.flush(fd_);
        if (write_status.is_error()) {
            close();
            return;
        }
    }
    refresh_interest();
}

void Connection::on_writable() {
    const Status write_status = output_.flush(fd_);
    if (write_status.is_error()) {
        close();
        return;
    }
    refresh_interest();
}

}  // namespace kvcore::net
