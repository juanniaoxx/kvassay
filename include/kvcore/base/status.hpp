#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace kvcore {

/// 错误码。热路径一律用返回值传递，不抛异常。
enum class StatusCode : std::uint8_t {
    kOk = 0,
    kNotFound,
    kInvalidArgument,
    kOutOfMemory,
    kIoError,
    kClosed,
    kProtocolError,
};

/// 轻量错误对象：成功时 message 为空。
class Status {
public:
    static Status ok() noexcept {
        return Status{StatusCode::kOk, {}};
    }

    Status(StatusCode code, std::string_view message) : code_(code), message_(message) {}

    [[nodiscard]] bool is_ok() const noexcept {
        return code_ == StatusCode::kOk;
    }

    [[nodiscard]] bool is_error() const noexcept {
        return !is_ok();
    }

    [[nodiscard]] StatusCode code() const noexcept {
        return code_;
    }

    [[nodiscard]] std::string_view message() const noexcept {
        return message_;
    }

private:
    StatusCode code_;
    std::string message_;
};

/// 稳定字符串，用于日志与 INFO 输出。
std::string_view to_string(StatusCode code) noexcept;

}  // namespace kvcore
