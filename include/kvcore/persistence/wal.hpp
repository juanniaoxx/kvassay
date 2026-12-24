#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "kvcore/base/status.hpp"
#include "kvcore/protocol/command.hpp"

namespace kvcore::persistence {

struct WalOptions {
    std::string dir = "./kvcore-data";
    std::size_t segment_bytes = 64UL * 1024 * 1024;
    std::int64_t commit_interval_us = 2000;  ///< group commit 最大等待
    std::size_t commit_batch = 64;           ///< 攒够多少条立刻提交
};

struct WalStats {
    std::uint64_t fsync_count = 0;
    std::uint64_t fsync_max_us = 0;
    std::uint64_t fsync_slow_count = 0;
    std::uint64_t bytes_written = 0;
    std::uint64_t committed_seq = 0;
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
    /// 阻塞到调用前追加的记录都完成 fdatasync；用于测试与优雅退出。
    Status sync(std::int64_t timeout_ms = 5000);
    /// 后台提交循环：语义等价于一次 group commit。
    void commit_loop();
    void stop() noexcept;

    [[nodiscard]] std::uint64_t committed_seq() const noexcept {
        return committed_seq_.load(std::memory_order_acquire);
    }

    [[nodiscard]] WalStats stats() const;

private:
    struct Pending {
        std::uint64_t seq;
        std::string record;
    };

    Status rotate_active();
    Status write_bytes(const std::string& bytes);
    void record_fsync_latency(std::uint64_t elapsed_us);
    [[nodiscard]] Status fatal_status_locked() const;

    WalOptions options_;
    int active_fd_ = -1;
    std::int64_t active_segment_id_ = -1;
    std::size_t active_bytes_ = 0;
    std::uint64_t appended_seq_ = 0;
    std::atomic<std::uint64_t> committed_seq_{0};

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Pending> pending_;
    std::chrono::steady_clock::time_point first_pending_at_{};
    std::thread commit_thread_;
    bool opened_ = false;
    bool stopping_ = false;
    Status fatal_{StatusCode::kOk, {}};
    WalStats stats_;
};

}  // namespace kvcore::persistence
