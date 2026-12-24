#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "kvcore/base/status.hpp"
#include "kvcore/protocol/command.hpp"

namespace kvcore::persistence {

/// 段文件管理：只读段即 checkpoint，恢复时只重放尾段。
class SegmentManager {
 public:
  using ReplayFn = std::function<void(const Command&)>;

  SegmentManager(std::string dir, std::size_t segment_bytes);

  /// 关闭当前段并开新段，返回新段编号。
  Status roll(std::int64_t* new_id);
  /// 启动恢复：找到最新 checkpoint，顺序重放其后的段。
  Status replay_tail(const ReplayFn& apply);

  static constexpr std::uint32_t kRecordMagic = 0x4B56434Fu;  ///< "KVCO"

 private:
  std::string dir_;
  std::size_t segment_bytes_;
  std::int64_t active_id_ = -1;
};

}  // namespace kvcore::persistence
