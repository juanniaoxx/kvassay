#include "kvcore/net/acceptor.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <utility>

namespace kvcore::net {

Acceptor::Acceptor(EventLoop& loop, std::string host, std::uint16_t port)
    : loop_(loop), host_(std::move(host)), port_(port) {}

Acceptor::~Acceptor() {
    stop();
}

Status Acceptor::listen(int backlog) {
    if (listen_fd_ >= 0) {
        return Status{StatusCode::kInvalidArgument, "acceptor is already listening"};
    }

    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return Status{StatusCode::kIoError, "socket() failed"};
    }

    int reuse = 1;
    if (::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) != 0) {
        ::close(fd);
        return Status{StatusCode::kIoError, "setsockopt(SO_REUSEADDR) failed"};
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    if (::inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        return Status{StatusCode::kInvalidArgument, "invalid bind address"};
    }

    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return Status{StatusCode::kIoError, "bind() failed"};
    }
    if (::listen(fd, backlog) != 0) {
        ::close(fd);
        return Status{StatusCode::kIoError, "listen() failed"};
    }

    sockaddr_in bound{};
    socklen_t bound_len = sizeof(bound);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_len) != 0) {
        ::close(fd);
        return Status{StatusCode::kIoError, "getsockname() failed"};
    }
    port_ = ntohs(bound.sin_port);
    listen_fd_ = fd;
    return Status::ok();
}

void Acceptor::start(NewConnection on_new) {
    if (listen_fd_ < 0 || on_new_) {
        return;
    }
    on_new_ = std::move(on_new);
    const Status status = loop_.add(listen_fd_, EPOLLIN | EPOLLET, [this](std::uint32_t) {
        on_acceptable();
    });
    if (status.is_error()) {
        stop();
    }
}

void Acceptor::on_acceptable() {
    for (;;) {
        const int fd = ::accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            // ET readiness is consumed by draining the queue until EAGAIN.
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            break;
        }
        if (on_new_) {
            on_new_(fd);
        } else {
            ::close(fd);
        }
    }
}

void Acceptor::stop() noexcept {
    if (listen_fd_ < 0) {
        return;
    }
    loop_.remove(listen_fd_);
    ::close(listen_fd_);
    listen_fd_ = -1;
    on_new_ = nullptr;
}

}  // namespace kvcore::net
