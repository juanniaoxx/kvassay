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
  kUnknown,
};

struct Command {
  Verb verb = Verb::kUnknown;
  std::vector<std::string> args;   ///< 不含命令名本身
  std::int64_t ttl_ms = -1;        ///< SET 的 EX/PX 选项，-1 表示不过期
};

[[nodiscard]] Verb verb_from(std::string_view name) noexcept;
[[nodiscard]] std::string_view to_string(Verb verb) noexcept;

}  // namespace kvcore
