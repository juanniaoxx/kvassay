#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace kvcore::metrics {

/// 只放原子计数器；render 由 INFO 命令调用，不在热路径。
struct Metrics {
    std::atomic<std::uint64_t> commands_total{0};
    std::atomic<std::uint64_t> expired_keys{0};
    std::atomic<std::uint64_t> evicted_keys{0};
    std::atomic<std::uint64_t> fsync_count{0};
    std::atomic<std::uint64_t> fsync_max_us{0};
    std::atomic<std::uint64_t> fsync_slow_count{0};
    std::atomic<std::uint64_t> wal_bytes{0};

    [[nodiscard]] std::string render(std::size_t used_memory, std::size_t key_count) const;
};

}  // namespace kvcore::metrics
