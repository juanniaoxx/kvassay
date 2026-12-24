#include "kvcore/storage/evict.hpp"

#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace kvcore {

LruEvictor::LruEvictor(Dict& dict, Clock& clock, std::size_t max_memory_bytes)
    : dict_(dict), clock_(clock), max_memory_bytes_(max_memory_bytes) {}

std::size_t LruEvictor::evict_if_needed() {
    if (max_memory_bytes_ == 0) {
        return 0;
    }
    std::size_t evicted = 0;
    while (dict_.estimated_memory_bytes() > max_memory_bytes_) {
        const std::vector<std::string> keys = dict_.sample_keys(kLruSample);
        if (keys.empty()) {
            break;
        }

        std::optional<std::string> victim;
        std::int64_t oldest_access = std::numeric_limits<std::int64_t>::max();
        for (const std::string& key : keys) {
            const std::optional<Entry> entry = dict_.get(key);
            if (!entry.has_value()) {
                continue;
            }
            if (!victim.has_value() || entry->last_access_ms < oldest_access) {
                victim = key;
                oldest_access = entry->last_access_ms;
            }
        }
        if (!victim.has_value() || !dict_.erase(*victim)) {
            break;
        }
        ++evicted;
    }
    return evicted;
}

}  // namespace kvcore
