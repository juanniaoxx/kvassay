#include "kvcore/storage/expire.hpp"

namespace kvcore {

Expirer::Expirer(Dict& dict, Clock& clock) : dict_(dict), clock_(clock) {}

// TODO(P2): bool Expirer::remove_if_expired(...)
// TODO(P2): std::size_t Expirer::active_expire_cycle()
//           提示：采样 kSampleSize 个 key，过期比例超过 kExpireRatioThreshold 就再来一轮，
//           最多 kMaxRounds 轮 —— 这是"用 CPU 上限换 RSS 收敛"的取舍点。

}  // namespace kvcore
