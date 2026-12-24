#include "kvcore/net/acceptor.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <utility>

namespace kvcore::net {

Acceptor::Acceptor(EventLoop& loop, std::string host, std::uint16_t port)
    : loop_(loop), host_(std::move(host)), port_(port) {}

Acceptor::~Acceptor() {
  if (listen_fd_ >= 0) {
    ::close(listen_fd_);
  }
}

Status Acceptor::listen(int backlog) {
  if (listen_fd_ >= 0) {
    return Status{StatusCode::kInvalidArgument, "acceptor is already listening"};
  }

  // SOCK_NONBLOCK: 监听 fd 本身非阻塞，accept4 才不会卡住事件循环。
  // SOCK_CLOEXEC : fork+exec 时不把 fd 漏给子进程（本项目以后要 fork 做压测辅助）。
  const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return Status{StatusCode::kIoError, "socket() failed"};
  }

  // 不设它，进程重启后 bind 会 EADDRINUSE（TIME_WAIT 里的旧连接还占着端口）。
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

  // backlog 只是"内核愿意替你排多少"的上限提示，不是硬保证。
  if (::listen(fd, backlog) != 0) {
    ::close(fd);
    return Status{StatusCode::kIoError, "listen() failed"};
  }

  listen_fd_ = fd;
  return Status::ok();
}

// TODO(P0 Step 2): void Acceptor::start(NewConnection on_new)
//   1. 保存 on_new
//   2. loop_.add(listen_fd_, EPOLLIN | EPOLLET, [this](uint32_t){ on_acceptable(); })
//
// TODO(P0 Step 3): void Acceptor::on_acceptable()
//   1. while (true) { accept4(...) ; 失败时看 errno == EAGAIN 就 break }
//   2. 别只 accept 一次 —— ET 只通知一次，剩下的连接会烂在队列里。
//
// TODO(P0 Step 4): void Acceptor::stop() noexcept  -> loop_.remove(listen_fd_); close

}  // namespace kvcore::net
