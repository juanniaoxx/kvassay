#include "kvcore/storage/evict.hpp"

namespace kvcore {

LruEvictor::LruEvictor(Dict& dict, Clock& clock, std::size_t max_memory_bytes)
    : dict_(dict), clock_(clock), max_memory_bytes_(max_memory_bytes) {}

// TODO(P2): std::size_t LruEvictor::evict_if_needed()
//           提示：采样 kLruSample 个 key，淘汰 last_access_ms 最小的那个，
//           直到估算内存回到水位以下或无可淘汰。

}  // namespace kvcore
