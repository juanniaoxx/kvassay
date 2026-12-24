#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "kvcore/base/status.hpp"

namespace kvcore::net {

/// 读缓冲：累积内核数据并提供可读区间，协议层只读不拷贝。
class InputBuffer {
public:
    /// Append bytes from memory. Intended for parser tests and protocol adapters.
    void append(std::string_view bytes);

    /// 循环 read 到 EAGAIN，返回本次新增的字节数。
    Status read_from(int fd);

    /// 对端是否已有序关闭写方向。
    [[nodiscard]] bool eof() const noexcept {
        return eof_;
    }

    /// 未消费的可读区间；下次 read_from 后失效。
    [[nodiscard]] std::string_view data() const noexcept {
        return std::string_view(buf_).substr(read_pos_);
    }

    void consume(std::size_t bytes) noexcept;

    [[nodiscard]] std::size_t readable_bytes() const noexcept {
        return buf_.size() - read_pos_;
    }

private:
    std::string buf_;
    std::size_t read_pos_ = 0;
    bool eof_ = false;
};

/// 写缓冲：非阻塞写遇到 EAGAIN 时保留剩余字节，等 EPOLLOUT 续写。
class OutputBuffer {
public:
    void append(std::string_view bytes);
    /// 尽量把剩余字节写回内核；EAGAIN 不算错误。
    Status flush(int fd);

    [[nodiscard]] std::size_t write_remaining() const noexcept {
        return buf_.size() - write_pos_;
    }

    [[nodiscard]] bool empty() const noexcept {
        return write_remaining() == 0;
    }

    void clear() noexcept;

private:
    std::string buf_;
    std::size_t write_pos_ = 0;
};

}  // namespace kvcore::net
