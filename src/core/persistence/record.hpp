#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "kvcore/base/status.hpp"
#include "kvcore/persistence/segment.hpp"
#include "kvcore/protocol/command.hpp"

namespace kvcore::persistence::detail {

using ReplayCallback = std::function<void(const Command&)>;

struct ScanOutcome {
    std::size_t valid_bytes = 0;
    std::size_t records = 0;
    bool repair_needed = false;
};

/// A WAL segment file is a sequence of magic/len/crc/payload records.
[[nodiscard]] std::string encode_record(const Command& command);
[[nodiscard]] Status scan_segment(const std::string& path, const ReplayCallback& apply,
                                  bool truncate_damaged_tail, ScanOutcome* outcome);

[[nodiscard]] std::string segment_path(const std::string& dir, std::int64_t id);
[[nodiscard]] std::vector<std::int64_t> list_segment_ids(const std::string& dir);
[[nodiscard]] Status ensure_directory(const std::string& dir);
[[nodiscard]] Status sync_directory(const std::string& dir);

}  // namespace kvcore::persistence::detail
