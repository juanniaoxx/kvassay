#include "kvcore/persistence/segment.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "record.hpp"

namespace kvcore::persistence {

SegmentManager::SegmentManager(std::string dir, std::size_t segment_bytes)
    : dir_(std::move(dir)), segment_bytes_(segment_bytes) {}

Status SegmentManager::roll(std::int64_t* new_id) {
    const Status directory_status = detail::ensure_directory(dir_);
    if (directory_status.is_error()) {
        return directory_status;
    }
    std::int64_t next = 1;
    for (const std::int64_t id : detail::list_segment_ids(dir_)) {
        if (id >= next) {
            next = id + 1;
        }
    }
    for (;;) {
        const std::string path = detail::segment_path(dir_, next);
        const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0) {
            ::close(fd);
            const Status sync_status = detail::sync_directory(dir_);
            if (sync_status.is_error()) {
                return sync_status;
            }
            active_id_ = next;
            if (new_id != nullptr) {
                *new_id = next;
            }
            return Status::ok();
        }
        if (errno != EEXIST) {
            return Status{StatusCode::kIoError, "failed to create WAL segment"};
        }
        ++next;
    }
}

Status SegmentManager::replay_tail(const ReplayFn& apply) {
    const Status directory_status = detail::ensure_directory(dir_);
    if (directory_status.is_error()) {
        return directory_status;
    }
    const std::vector<std::int64_t> ids = detail::list_segment_ids(dir_);
    for (const std::int64_t id : ids) {
        detail::ScanOutcome outcome;
        const Status status =
            detail::scan_segment(detail::segment_path(dir_, id), apply, true, &outcome);
        if (status.is_error()) {
            return status;
        }
        active_id_ = id;
    }
    return Status::ok();
}

}  // namespace kvcore::persistence
