#include "kvcore/storage/expire.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace kvcore {

Expirer::Expirer(Dict& dict, Clock& clock) : dict_(dict), clock_(clock) {}

bool Expirer::remove_if_expired(std::string_view key, const Entry& entry) {
    if (entry.expire_at_ms < 0 || clock_.now_ms() < entry.expire_at_ms) {
        return false;
    }
    return dict_.erase(key);
}

std::size_t Expirer::active_expire_cycle() {
    std::size_t deleted = 0;
    for (std::size_t round = 0; round < kMaxRounds; ++round) {
        const std::vector<std::string> keys = dict_.sample_keys(kSampleSize);
        if (keys.empty()) {
            break;
        }
        std::size_t expired = 0;
        for (const std::string& key : keys) {
            const std::optional<Entry> entry = dict_.get(key);
            if (entry.has_value() && remove_if_expired(key, *entry)) {
                ++expired;
            }
        }
        deleted += expired;
        if (expired == 0 || static_cast<double>(expired) / static_cast<double>(keys.size()) <=
                                kExpireRatioThreshold) {
            break;
        }
    }
    return deleted;
}

}  // namespace kvcore
