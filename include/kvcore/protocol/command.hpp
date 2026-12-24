#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace kvcore {

/// 支持的命令集合：只做 REDIS 子集，够跑通协议与压测即可。
enum class Verb : std::uint8_t {
    kPing,
    kGet,
    kSet,
    kDel,
    kExists,
    kExpire,
    kTtl,
    kIncr,
    kScan,
    kInfo,
    kDbsize,
    kEcho,
    kUnknown,
};

struct Command {
    Verb verb = Verb::kUnknown;
    std::vector<std::string> args;  ///< 不含命令名本身
    std::int64_t ttl_ms = -1;       ///< SET 的 EX/PX 选项，-1 表示不过期
    /// WAL 中记录的绝对过期时刻（Unix 毫秒）；-1 表示不过期。
    /// 入站命令只设置 ttl_ms，服务端落库前把它换算为这个字段。
    std::int64_t expire_at_ms = -1;
};

[[nodiscard]] Verb verb_from(std::string_view name) noexcept;
[[nodiscard]] std::string_view to_string(Verb verb) noexcept;

}  // namespace kvcore
