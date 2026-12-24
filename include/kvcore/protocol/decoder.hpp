#pragma once

#include <cstddef>

#include "kvcore/net/buffer.hpp"
#include "kvcore/protocol/command.hpp"

namespace kvcore::protocol {

enum class DecodeResult {
    kComplete,    ///< 产出一条命令
    kIncomplete,  ///< 数据不够，等下一次 read
    kError,       ///< 协议非法，调用方应直接关闭连接
};

/// 增量解析器：从 InputBuffer 中取出 0..N 条命令，不持有跨次状态。
class RespDecoder {
public:
    DecodeResult next(net::InputBuffer& in, Command& out);

    static constexpr std::size_t kMaxBulkLen = 64UL * 1024 * 1024;
    static constexpr std::size_t kMaxArgs = 1024;
};

}  // namespace kvcore::protocol
