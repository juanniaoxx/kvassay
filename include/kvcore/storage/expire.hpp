#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "kvcore/base/clock.hpp"
#include "kvcore/storage/dict.hpp"

namespace kvcore {

/// 过期策略：惰性删除 + 定时抽样清理，不使用每 key 一个定时器。
class Expirer {
public:
    Expirer(Dict& dict, Clock& clock);

    /// 惰性路径：键已过期则删除并返回 true。
    bool remove_if_expired(std::string_view key, const Entry& entry);

    /// 主动路径：一轮最多 kMaxRounds 次采样，返回删除的 key 数。
    std::size_t active_expire_cycle();

    static constexpr std::size_t kSampleSize = 20;
    static constexpr std::size_t kMaxRounds = 16;
    static constexpr double kExpireRatioThreshold = 0.25;
    static constexpr std::int64_t kCronIntervalMs = 100;

private:
    Dict& dict_;
    Clock& clock_;
};

}  // namespace kvcore
