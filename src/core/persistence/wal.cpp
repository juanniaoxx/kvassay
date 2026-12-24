#include "kvcore/persistence/wal.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "record.hpp"

namespace kvcore::persistence {

namespace {

using Clock = std::chrono::steady_clock;

std::uint64_t elapsed_us(Clock::time_point begin, Clock::time_point end) {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(end - begin).count());
}

}  // namespace

Wal::Wal(WalOptions options) : options_(std::move(options)) {
    if (options_.segment_bytes == 0) {
        options_.segment_bytes = 64UL * 1024 * 1024;
    }
    if (options_.commit_batch == 0) {
        options_.commit_batch = 1;
    }
    if (options_.commit_interval_us < 0) {
        options_.commit_interval_us = 0;
    }
}

Wal::~Wal() {
    stop();
}

Status Wal::open() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (opened_) {
            return Status{StatusCode::kInvalidArgument, "WAL is already open"};
        }
        if (stopping_) {
            return Status{StatusCode::kClosed, "WAL has been stopped"};
        }
    }
    const Status directory_status = detail::ensure_directory(options_.dir);
    if (directory_status.is_error()) {
        return directory_status;
    }

    const std::vector<std::int64_t> ids = detail::list_segment_ids(options_.dir);
    bool created = false;
    std::int64_t active_id = 1;
    if (!ids.empty()) {
        active_id = ids.back();
    }

    const std::string path = detail::segment_path(options_.dir, active_id);
    if (!ids.empty()) {
        detail::ScanOutcome outcome;
        const Status scan_status = detail::scan_segment(path, {}, true, &outcome);
        if (scan_status.is_error()) {
            return scan_status;
        }
    }

    const int existing_fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (existing_fd < 0) {
        return Status{StatusCode::kIoError, "failed to open WAL segment for append"};
    }
    created = ids.empty();
    struct stat info{};
    if (::fstat(existing_fd, &info) != 0) {
        ::close(existing_fd);
        return Status{StatusCode::kIoError, "failed to stat WAL segment"};
    }
    active_fd_ = existing_fd;
    active_segment_id_ = active_id;
    active_bytes_ = static_cast<std::size_t>(info.st_size);

    if (created) {
        const Status sync_status = detail::sync_directory(options_.dir);
        if (sync_status.is_error()) {
            ::close(active_fd_);
            active_fd_ = -1;
            return sync_status;
        }
    }
    if (options_.segment_bytes > 0 && active_bytes_ >= options_.segment_bytes) {
        const Status rotate_status = rotate_active();
        if (rotate_status.is_error()) {
            return rotate_status;
        }
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        pending_.clear();
        first_pending_at_ = {};
        appended_seq_ = 0;
        committed_seq_.store(0, std::memory_order_release);
        fatal_ = Status::ok();
        stats_ = WalStats{};
        stopping_ = false;
        opened_ = true;
    }
    commit_thread_ = std::thread([this]() {
        commit_loop();
    });
    return Status::ok();
}

Status Wal::write_bytes(const std::string& bytes) {
    if (active_fd_ < 0) {
        return Status{StatusCode::kClosed, "WAL segment is not open"};
    }
    std::size_t written = 0;
    while (written < bytes.size()) {
        const ssize_t n = ::write(active_fd_, bytes.data() + written, bytes.size() - written);
        if (n > 0) {
            written += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return Status{StatusCode::kIoError, "failed to append WAL record"};
    }
    return Status::ok();
}

Status Wal::rotate_active() {
    if (active_fd_ >= 0) {
        if (::close(active_fd_) != 0) {
            active_fd_ = -1;
            return Status{StatusCode::kIoError, "failed to close WAL segment"};
        }
        active_fd_ = -1;
    }

    std::int64_t next = active_segment_id_ + 1;
    int fd = -1;
    for (int attempt = 0; attempt < 1000; ++attempt, ++next) {
        const std::string path = detail::segment_path(options_.dir, next);
        fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            return Status{StatusCode::kIoError, "failed to create WAL segment"};
        }
    }
    if (fd < 0) {
        return Status{StatusCode::kIoError, "failed to allocate a new WAL segment"};
    }
    active_fd_ = fd;
    active_segment_id_ = next;
    active_bytes_ = 0;
    return detail::sync_directory(options_.dir);
}

Status Wal::append(const Command& command) {
    std::string record = detail::encode_record(command);
    std::lock_guard<std::mutex> lock(mu_);
    if (!opened_ || stopping_) {
        return Status{StatusCode::kClosed, "WAL is not accepting writes"};
    }
    if (fatal_.is_error()) {
        return fatal_;
    }
    if (pending_.empty()) {
        first_pending_at_ = Clock::now();
    }
    pending_.push_back(Pending{++appended_seq_, std::move(record)});
    cv_.notify_one();
    return Status::ok();
}

Status Wal::fatal_status_locked() const {
    return fatal_;
}

void Wal::record_fsync_latency(std::uint64_t elapsed) {
    ++stats_.fsync_count;
    stats_.fsync_max_us = std::max(stats_.fsync_max_us, elapsed);
    if (elapsed > 5000) {
        ++stats_.fsync_slow_count;
    }
}

Status Wal::sync(std::int64_t timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    if (!opened_) {
        return fatal_.is_error() ? fatal_ : Status{StatusCode::kClosed, "WAL is not open"};
    }
    const std::uint64_t target = appended_seq_;
    if (committed_seq_.load(std::memory_order_acquire) >= target) {
        return fatal_status_locked();
    }
    const auto ready = [this, target]() {
        return committed_seq_.load(std::memory_order_acquire) >= target || fatal_.is_error();
    };
    if (timeout_ms < 0) {
        cv_.wait(lock, ready);
    } else if (!cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready)) {
        return Status{StatusCode::kIoError, "timed out waiting for WAL commit"};
    }
    if (fatal_.is_error()) {
        return fatal_;
    }
    if (committed_seq_.load(std::memory_order_acquire) < target) {
        return Status{StatusCode::kIoError, "WAL commit did not complete"};
    }
    return Status::ok();
}

void Wal::commit_loop() {
    std::unique_lock<std::mutex> lock(mu_);
    for (;;) {
        if (pending_.empty()) {
            if (stopping_) {
                break;
            }
            cv_.wait(lock, [this]() {
                return stopping_ || !pending_.empty();
            });
            continue;
        }

        const auto deadline =
            first_pending_at_ + std::chrono::microseconds(options_.commit_interval_us);
        while (!stopping_ && pending_.size() < options_.commit_batch) {
            if (cv_.wait_until(lock, deadline) == std::cv_status::timeout) {
                break;
            }
        }
        if (pending_.empty()) {
            continue;
        }

        std::deque<Pending> batch;
        batch.swap(pending_);
        first_pending_at_ = {};
        lock.unlock();

        Status status = Status::ok();
        std::uint64_t bytes_in_batch = 0;
        for (const Pending& pending : batch) {
            status = write_bytes(pending.record);
            if (status.is_error()) {
                break;
            }
            active_bytes_ += pending.record.size();
            bytes_in_batch += pending.record.size();
        }

        std::uint64_t elapsed = 0;
        if (status.is_ok()) {
            const auto begin = Clock::now();
            if (::fdatasync(active_fd_) != 0) {
                status = Status{StatusCode::kIoError, "fdatasync failed"};
            }
            elapsed = elapsed_us(begin, Clock::now());
        }
        if (status.is_ok() && active_bytes_ >= options_.segment_bytes) {
            status = rotate_active();
        }

        lock.lock();
        if (status.is_ok()) {
            committed_seq_.store(batch.back().seq, std::memory_order_release);
            stats_.bytes_written += bytes_in_batch;
            record_fsync_latency(elapsed);
        } else {
            fatal_ = status;
            stopping_ = true;
        }
        cv_.notify_all();
        if (fatal_.is_error()) {
            break;
        }
    }
}

void Wal::stop() noexcept {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (commit_thread_.joinable()) {
        commit_thread_.join();
    }
    if (active_fd_ >= 0) {
        ::close(active_fd_);
        active_fd_ = -1;
    }
    std::lock_guard<std::mutex> lock(mu_);
    opened_ = false;
    pending_.clear();
    first_pending_at_ = {};
}

WalStats Wal::stats() const {
    std::lock_guard<std::mutex> lock(mu_);
    WalStats result = stats_;
    result.committed_seq = committed_seq_.load(std::memory_order_acquire);
    return result;
}

}  // namespace kvcore::persistence
