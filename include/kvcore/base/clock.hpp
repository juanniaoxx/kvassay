#pragma once

#include <cstdint>

namespace kvcore {

/// 时间源接口：过期与淘汰逻辑只依赖它，单测可注入假时钟。
class Clock {
public:
    virtual ~Clock() = default;

    /// 单调毫秒时间，不受系统时钟回拨影响。
    [[nodiscard]] virtual std::int64_t now_ms() const = 0;
};

/// 生产实现：基于 CLOCK_MONOTONIC。
class SteadyClock final : public Clock {
public:
    [[nodiscard]] std::int64_t now_ms() const override;
};

}  // namespace kvcore
