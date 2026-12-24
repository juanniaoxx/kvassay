#pragma once

#include <cstddef>

#include "kvcore/base/clock.hpp"
#include "kvcore/storage/dict.hpp"

namespace kvcore {

/// 近似 LRU：采样 kLruSample 个 key，淘汰 last_access_ms 最小的那个。
class LruEvictor {
public:
    LruEvictor(Dict& dict, Clock& clock, std::size_t max_memory_bytes);

    /// 内存超限时执行淘汰，返回本轮淘汰数量；0 表示不限制内存。
    std::size_t evict_if_needed();

    static constexpr std::size_t kLruSample = 5;

private:
    Dict& dict_;
    Clock& clock_;
    const std::size_t max_memory_bytes_;
};

}  // namespace kvcore
