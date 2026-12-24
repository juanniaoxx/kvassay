#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "kvcore/base/status.hpp"
#include "kvcore/protocol/command.hpp"

namespace kvcore::persistence {

struct WalOptions {
  std::string dir = "./kvcore-data";
  std::size_t segment_bytes = 64UL * 1024 * 1024;
  std::int64_t commit_interval_us = 2000;  ///< group commit 最大等待
  std::size_t commit_batch = 64;           ///< 攒够多少条立刻提交
};

/// WAL：主线程只 write，后台线程按 batch/interval 做 fdatasync。
class Wal {
 public:
  explicit Wal(WalOptions options);
  ~Wal();
  Wal(const Wal&) = delete;
  Wal& operator=(const Wal&) = delete;

  Status open();
  /// 追加一条命令，不保证已落盘。
  Status append(const Command& cmd);
  /// 后台提交循环：语义等价于一次 group commit。
  void commit_loop();
  void stop() noexcept;

  [[nodiscard]] std::uint64_t committed_seq() const noexcept { return committed_seq_; }

 private:
  WalOptions options_;
  int active_fd_ = -1;
  std::int64_t active_segment_id_ = -1;
  std::uint64_t appended_seq_ = 0;
  std::uint64_t committed_seq_ = 0;

  std::mutex mu_;
  std::condition_variable cv_;
  std::vector<std::string> pending_;
  std::thread commit_thread_;
  bool stopping_ = false;
};

}  // namespace kvcore::persistence
