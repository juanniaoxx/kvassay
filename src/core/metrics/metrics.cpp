#include "kvcore/metrics/metrics.hpp"

#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>

namespace kvcore::metrics {

namespace {

std::string human_bytes(std::size_t bytes) {
    static constexpr const char* kUnits[] = {"B", "K", "M", "G", "T"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < sizeof(kUnits) / sizeof(kUnits[0])) {
        value /= 1024.0;
        ++unit;
    }
    std::ostringstream out;
    out << std::fixed << std::setprecision(unit == 0 ? 0 : 1) << value << kUnits[unit];
    return out.str();
}

}  // namespace

std::string Metrics::render(std::size_t used_memory, std::size_t key_count) const {
    std::ostringstream out;
    out << "# Stats\r\n"
        << "total_commands_processed:" << commands_total.load(std::memory_order_relaxed) << "\r\n"
        << "expired_keys:" << expired_keys.load(std::memory_order_relaxed) << "\r\n"
        << "evicted_keys:" << evicted_keys.load(std::memory_order_relaxed) << "\r\n"
        << "fsync_count:" << fsync_count.load(std::memory_order_relaxed) << "\r\n"
        << "fsync_max_us:" << fsync_max_us.load(std::memory_order_relaxed) << "\r\n"
        << "fsync_slow_count:" << fsync_slow_count.load(std::memory_order_relaxed) << "\r\n"
        << "wal_bytes:" << wal_bytes.load(std::memory_order_relaxed) << "\r\n"
        << "# Memory\r\n"
        << "used_memory_rss:" << used_memory << "\r\n"
        << "used_memory_human:" << human_bytes(used_memory) << "\r\n"
        << "# Keyspace\r\n"
        << "db0:keys=" << key_count << "\r\n";
    return out.str();
}

}  // namespace kvcore::metrics
