#include "kvcore/base/clock.hpp"

#include <time.h>

namespace kvcore {

std::int64_t SteadyClock::now_ms() const {
    timespec ts{};
    // CLOCK_MONOTONIC 不回拨：系统改时间不会让 TTL 提前/滞后。
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000 +
           static_cast<std::int64_t>(ts.tv_nsec) / 1000000;
}

}  // namespace kvcore
