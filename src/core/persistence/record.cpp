#include "record.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

namespace kvcore::persistence::detail {

namespace {

constexpr std::size_t kRecordHeaderBytes = 12;
constexpr std::size_t kCommandHeaderBytes = 24;
constexpr std::uint8_t kPayloadVersion = 1;
constexpr std::size_t kMaxRecordBytes = 256UL * 1024 * 1024;
constexpr std::string_view kSegmentPrefix = "wal-";
constexpr std::string_view kSegmentSuffix = ".log";

void append_u32(std::string& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

void append_u64(std::string& out, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

std::uint32_t read_u32(std::string_view data, std::size_t offset) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(
                     static_cast<unsigned char>(data[offset + static_cast<std::size_t>(i)]))
                 << (i * 8);
    }
    return value;
}

std::uint64_t read_u64(std::string_view data, std::size_t offset) {
    std::uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<std::uint64_t>(
                     static_cast<unsigned char>(data[offset + static_cast<std::size_t>(i)]))
                 << (i * 8);
    }
    return value;
}

std::uint32_t crc32(std::string_view data) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t crc = i;
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc & 1U) != 0 ? (crc >> 1U) ^ 0xEDB88320U : crc >> 1U;
            }
            values[i] = crc;
        }
        return values;
    }();
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const unsigned char byte : data) {
        crc = table[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
    }
    return ~crc;
}

std::string encode_command(const Command& command) {
    std::string payload;
    payload.reserve(kCommandHeaderBytes + 64);
    payload.push_back(static_cast<char>(kPayloadVersion));
    payload.push_back(static_cast<char>(command.verb));
    payload.push_back('\0');
    payload.push_back('\0');
    append_u64(payload, static_cast<std::uint64_t>(command.ttl_ms));
    append_u64(payload, static_cast<std::uint64_t>(command.expire_at_ms));
    append_u32(payload, static_cast<std::uint32_t>(command.args.size()));
    for (const std::string& arg : command.args) {
        append_u32(payload, static_cast<std::uint32_t>(arg.size()));
        payload.append(arg);
    }
    return payload;
}

bool decode_command(std::string_view payload, Command* command) {
    if (payload.size() < kCommandHeaderBytes ||
        static_cast<std::uint8_t>(payload[0]) != kPayloadVersion) {
        return false;
    }
    const auto verb = static_cast<Verb>(static_cast<unsigned char>(payload[1]));
    if (verb > Verb::kUnknown) {
        return false;
    }
    Command decoded;
    decoded.verb = verb;
    decoded.ttl_ms = static_cast<std::int64_t>(read_u64(payload, 4));
    decoded.expire_at_ms = static_cast<std::int64_t>(read_u64(payload, 12));
    const std::uint32_t argc = read_u32(payload, 20);
    if (argc > 1024) {
        return false;
    }
    decoded.args.reserve(argc);
    std::size_t offset = kCommandHeaderBytes;
    for (std::uint32_t i = 0; i < argc; ++i) {
        if (payload.size() - offset < 4) {
            return false;
        }
        const std::uint32_t arg_size = read_u32(payload, offset);
        offset += 4;
        if (payload.size() - offset < arg_size) {
            return false;
        }
        decoded.args.emplace_back(payload.substr(offset, arg_size));
        offset += arg_size;
    }
    if (offset != payload.size()) {
        return false;
    }
    *command = std::move(decoded);
    return true;
}

bool parse_segment_id(std::string_view name, std::int64_t* id) {
    if (!name.starts_with(kSegmentPrefix) || !name.ends_with(kSegmentSuffix)) {
        return false;
    }
    const std::string_view digits = name.substr(
        kSegmentPrefix.size(), name.size() - kSegmentPrefix.size() - kSegmentSuffix.size());
    // IDs are zero-padded to 20 characters, so leading zeroes can make the
    // textual form longer than the decimal representation of int64_t::max().
    if (digits.empty() || digits.size() > 20) {
        return false;
    }
    std::int64_t parsed = 0;
    const char* begin = digits.data();
    const char* end = begin + digits.size();
    const auto [ptr, ec] = std::from_chars(begin, end, parsed);
    if (ec != std::errc{} || ptr != end || parsed < 0) {
        return false;
    }
    *id = parsed;
    return true;
}

}  // namespace

std::string encode_record(const Command& command) {
    const std::string payload = encode_command(command);
    std::string record;
    record.reserve(kRecordHeaderBytes + payload.size());
    append_u32(record, SegmentManager::kRecordMagic);
    append_u32(record, static_cast<std::uint32_t>(payload.size()));
    append_u32(record, crc32(payload));
    record.append(payload);
    return record;
}

Status scan_segment(const std::string& path, const ReplayCallback& apply,
                    bool truncate_damaged_tail, ScanOutcome* outcome) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return Status{StatusCode::kIoError, "failed to open WAL segment"};
    }
    const std::string bytes((std::istreambuf_iterator<char>(file)),
                            std::istreambuf_iterator<char>());
    if (file.bad()) {
        return Status{StatusCode::kIoError, "failed to read WAL segment"};
    }

    std::size_t position = 0;
    ScanOutcome scanned;
    while (position < bytes.size()) {
        if (bytes.size() - position < kRecordHeaderBytes) {
            scanned.repair_needed = true;
            break;
        }
        const std::uint32_t magic = read_u32(bytes, position);
        const std::uint32_t length = read_u32(bytes, position + 4);
        const std::uint32_t expected_crc = read_u32(bytes, position + 8);
        if (magic != SegmentManager::kRecordMagic || length > kMaxRecordBytes ||
            bytes.size() - position - kRecordHeaderBytes < length) {
            scanned.repair_needed = true;
            break;
        }
        const std::string_view payload =
            std::string_view(bytes).substr(position + kRecordHeaderBytes, length);
        if (crc32(payload) != expected_crc) {
            scanned.repair_needed = true;
            break;
        }
        Command command;
        if (!decode_command(payload, &command)) {
            scanned.repair_needed = true;
            break;
        }
        if (apply) {
            apply(command);
        }
        position += kRecordHeaderBytes + length;
        scanned.valid_bytes = position;
        ++scanned.records;
    }

    if (scanned.repair_needed && truncate_damaged_tail) {
        const int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
        if (fd < 0 || ::ftruncate(fd, static_cast<off_t>(scanned.valid_bytes)) != 0 ||
            ::fsync(fd) != 0) {
            if (fd >= 0) {
                ::close(fd);
            }
            return Status{StatusCode::kIoError, "failed to repair WAL tail"};
        }
        ::close(fd);
    }
    if (outcome != nullptr) {
        *outcome = scanned;
    }
    return Status::ok();
}

std::string segment_path(const std::string& dir, std::int64_t id) {
    std::string digits = std::to_string(id);
    if (digits.size() < 20) {
        digits.insert(0, 20 - digits.size(), '0');
    }
    return (std::filesystem::path(dir) /
            (std::string(kSegmentPrefix) + digits + std::string(kSegmentSuffix)))
        .string();
}

std::vector<std::int64_t> list_segment_ids(const std::string& dir) {
    std::vector<std::int64_t> ids;
    std::error_code error;
    if (!std::filesystem::exists(dir, error) || error) {
        return ids;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, error)) {
        if (error) {
            break;
        }
        if (!entry.is_regular_file(error)) {
            continue;
        }
        std::int64_t id = 0;
        if (parse_segment_id(entry.path().filename().string(), &id)) {
            ids.push_back(id);
        }
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

Status ensure_directory(const std::string& dir) {
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error) {
        return Status{StatusCode::kIoError, "failed to create WAL directory"};
    }
    return Status::ok();
}

Status sync_directory(const std::string& dir) {
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        return Status{StatusCode::kIoError, "failed to open WAL directory"};
    }
    const int result = ::fsync(fd);
    ::close(fd);
    return result == 0 ? Status::ok()
                       : Status{StatusCode::kIoError, "failed to sync WAL directory"};
}

}  // namespace kvcore::persistence::detail
