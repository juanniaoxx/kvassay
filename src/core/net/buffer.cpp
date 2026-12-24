#include "kvcore/net/buffer.hpp"

#include <sys/socket.h>

#include <cerrno>
#include <cstddef>

namespace kvcore::net {

void InputBuffer::append(std::string_view bytes) {
    buf_.append(bytes);
}

Status InputBuffer::read_from(int fd) {
    char chunk[64 * 1024];
    for (;;) {
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n > 0) {
            buf_.append(chunk, static_cast<std::size_t>(n));
            continue;
        }
        if (n == 0) {
            eof_ = true;
            return Status::ok();
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return Status::ok();
        }
        return Status{StatusCode::kIoError, "recv failed"};
    }
}

void InputBuffer::consume(std::size_t bytes) noexcept {
    if (bytes >= readable_bytes()) {
        buf_.clear();
        read_pos_ = 0;
        return;
    }
    read_pos_ += bytes;
    // Reclaim the consumed prefix in batches instead of moving the tail on
    // every parsed command.
    if (read_pos_ >= 4096 && read_pos_ * 2 >= buf_.size()) {
        buf_.erase(0, read_pos_);
        read_pos_ = 0;
    }
}

void OutputBuffer::append(std::string_view bytes) {
    buf_.append(bytes);
}

Status OutputBuffer::flush(int fd) {
    while (write_pos_ < buf_.size()) {
        const ssize_t n =
            ::send(fd, buf_.data() + write_pos_, buf_.size() - write_pos_, MSG_NOSIGNAL);
        if (n > 0) {
            write_pos_ += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return Status::ok();
        }
        if (n == 0) {
            return Status{StatusCode::kClosed, "peer closed during send"};
        }
        return Status{StatusCode::kIoError, "send failed"};
    }
    clear();
    return Status::ok();
}

void OutputBuffer::clear() noexcept {
    buf_.clear();
    write_pos_ = 0;
}

}  // namespace kvcore::net
