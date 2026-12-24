#include "kvcore/server/server.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace kvcore {

namespace {

constexpr std::int64_t kCronIntervalMs = Expirer::kCronIntervalMs;
constexpr std::size_t kDefaultScanCount = 10;
constexpr std::size_t kMaxScanCount = 1000;

std::string bulk_string(std::string_view value) {
    return "$" + std::to_string(value.size()) + "\r\n" + std::string(value) + "\r\n";
}

std::string error_string(std::string_view message) {
    return "-ERR " + std::string(message) + "\r\n";
}

std::string integer_string(std::int64_t value) {
    return ":" + std::to_string(value) + "\r\n";
}

bool equals_ignore_case(std::string_view lhs, std::string_view rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        auto left = static_cast<unsigned char>(lhs[i]);
        auto right = static_cast<unsigned char>(rhs[i]);
        if (left >= 'A' && left <= 'Z')
            left = static_cast<unsigned char>(left + ('a' - 'A'));
        if (right >= 'A' && right <= 'Z')
            right = static_cast<unsigned char>(right + ('a' - 'A'));
        if (left != right) {
            return false;
        }
    }
    return true;
}

bool parse_int64(std::string_view text, std::int64_t* value) {
    if (text.empty()) {
        return false;
    }
    const char* begin = text.data();
    const char* end = begin + text.size();
    if (*begin == '+') {
        ++begin;
        if (begin == end) {
            return false;
        }
    }
    const auto [ptr, error] = std::from_chars(begin, end, *value);
    return error == std::errc{} && ptr == end;
}

bool parse_uint64(std::string_view text, std::uint64_t* value) {
    if (text.empty()) {
        return false;
    }
    const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), *value);
    return error == std::errc{} && ptr == text.data() + text.size();
}

std::int64_t wall_now_ms() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

std::size_t read_rss_bytes() {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        constexpr std::string_view kPrefix = "VmRSS:";
        if (!std::string_view(line).starts_with(kPrefix)) {
            continue;
        }
        std::string_view rest = std::string_view(line).substr(kPrefix.size());
        while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
            rest.remove_prefix(1);
        }
        std::size_t end = 0;
        while (end < rest.size() && rest[end] >= '0' && rest[end] <= '9') {
            ++end;
        }
        std::uint64_t kilobytes = 0;
        if (end > 0 && parse_uint64(rest.substr(0, end), &kilobytes)) {
            return static_cast<std::size_t>(kilobytes * 1024ULL);
        }
    }
    return 0;
}

bool glob_match(std::string_view pattern, std::string_view text) {
    std::size_t pattern_pos = 0;
    std::size_t text_pos = 0;
    std::size_t star_pos = std::string_view::npos;
    std::size_t star_text = 0;
    while (text_pos < text.size()) {
        if (pattern_pos < pattern.size() &&
            (pattern[pattern_pos] == '?' || pattern[pattern_pos] == text[text_pos])) {
            ++pattern_pos;
            ++text_pos;
        } else if (pattern_pos < pattern.size() && pattern[pattern_pos] == '*') {
            star_pos = pattern_pos++;
            star_text = text_pos;
        } else if (star_pos != std::string_view::npos) {
            pattern_pos = star_pos + 1;
            ++star_text;
            text_pos = star_text;
        } else {
            return false;
        }
    }
    while (pattern_pos < pattern.size() && pattern[pattern_pos] == '*') {
        ++pattern_pos;
    }
    return pattern_pos == pattern.size();
}

}  // namespace

Server::Server(ServerOptions options, Clock& clock)
    : options_(std::move(options)),
      clock_(clock),
      loop_(),
      acceptor_(loop_, options_.host, options_.port),
      dict_(),
      expirer_(dict_, clock_),
      evictor_(dict_, clock_, options_.max_memory_bytes),
      metrics_() {}

Server::~Server() {
    stop();
}

Status Server::persist_command(const Command& command) {
    if (!options_.enable_persistence) {
        return Status::ok();
    }
    if (wal_ == nullptr) {
        return Status{StatusCode::kClosed, "WAL is not available"};
    }
    return wal_->append(command);
}

std::optional<Entry> Server::lookup_live(std::string_view key, bool touch) {
    const std::int64_t now = clock_.now_ms();
    std::optional<Entry> entry = dict_.get(key, touch ? now : -1);
    if (!entry.has_value()) {
        return std::nullopt;
    }
    if (entry->expire_at_ms >= 0 && now >= entry->expire_at_ms) {
        if (dict_.erase(key)) {
            metrics_.expired_keys.fetch_add(1, std::memory_order_relaxed);
        }
        return std::nullopt;
    }
    return entry;
}

void Server::evict_after_write() {
    const std::size_t evicted = evictor_.evict_if_needed();
    metrics_.evicted_keys.fetch_add(evicted, std::memory_order_relaxed);
}

void Server::expire_and_evict() {
    const std::size_t expired = expirer_.active_expire_cycle();
    metrics_.expired_keys.fetch_add(expired, std::memory_order_relaxed);
    evict_after_write();
}

void Server::apply_replayed_command(const Command& command) {
    switch (command.verb) {
        case Verb::kSet: {
            if (command.args.size() < 2) {
                return;
            }
            const std::string& key = command.args[0];
            const std::string& value = command.args[1];
            std::int64_t expire_monotonic = -1;
            if (command.expire_at_ms >= 0) {
                const std::int64_t wall_now = wall_now_ms();
                if (command.expire_at_ms <= wall_now) {
                    dict_.erase(key);
                    return;
                }
                expire_monotonic = clock_.now_ms() + (command.expire_at_ms - wall_now);
            }
            (void)dict_.set(key, value, expire_monotonic, clock_.now_ms());
            break;
        }
        case Verb::kDel:
            for (const std::string& key : command.args) {
                dict_.erase(key);
            }
            break;
        case Verb::kExpire: {
            if (command.args.size() < 2) {
                return;
            }
            const std::optional<Entry> entry = dict_.get(command.args[0]);
            std::int64_t seconds = 0;
            if (!entry.has_value() || !parse_int64(command.args[1], &seconds)) {
                return;
            }
            if (seconds <= 0) {
                dict_.erase(command.args[0]);
                return;
            }
            const std::int64_t now = clock_.now_ms();
            if (seconds > (std::numeric_limits<std::int64_t>::max() - now) / 1000) {
                return;
            }
            (void)dict_.set(command.args[0], entry->value, now + seconds * 1000, now);
            break;
        }
        default:
            break;
    }
}

Status Server::start() {
    if (started_) {
        return Status{StatusCode::kInvalidArgument, "server is already started"};
    }
    if (options_.enable_persistence) {
        segment_manager_ = std::make_unique<persistence::SegmentManager>(
            options_.wal.dir, options_.wal.segment_bytes);
        const Status replay_status = segment_manager_->replay_tail([this](const Command& command) {
            apply_replayed_command(command);
        });
        if (replay_status.is_error()) {
            return replay_status;
        }
        wal_ = std::make_unique<persistence::Wal>(options_.wal);
        const Status wal_status = wal_->open();
        if (wal_status.is_error()) {
            return wal_status;
        }
    }

    expire_and_evict();
    const Status listen_status = acceptor_.listen();
    if (listen_status.is_error()) {
        return listen_status;
    }
    acceptor_.start([this](int fd) {
        on_accept(fd);
    });
    loop_.run_after(kCronIntervalMs, [this]() {
        on_cron();
    });
    stopping_ = false;
    started_ = true;
    return Status::ok();
}

void Server::on_accept(int fd) {
    const std::uint64_t id = next_connection_id_++;
    auto connection = std::make_unique<net::Connection>(
        loop_, fd,
        [this](net::Connection& client, const Command& command) {
            (void)dispatch(client, command);
        },
        [this, id](int) {
            loop_.run_after(0, [this, id]() {
                connections_.erase(id);
            });
        });
    if (connection->closed()) {
        return;
    }
    connections_.emplace(id, std::move(connection));
}

void Server::on_cron() {
    if (stopping_) {
        return;
    }
    expire_and_evict();
    loop_.run_after(kCronIntervalMs, [this]() {
        on_cron();
    });
}

int Server::run() {
    if (!started_ || stopping_) {
        return 1;
    }
    loop_.run();
    stop();
    return 0;
}

void Server::stop() noexcept {
    if (stopping_) {
        return;
    }
    stopping_ = true;
    started_ = false;
    acceptor_.stop();
    for (auto& [id, connection] : connections_) {
        (void)id;
        connection->close();
    }
    loop_.stop();
    if (wal_ != nullptr) {
        wal_->stop();
    }
}

Status Server::dispatch(net::Connection& conn, const Command& command) {
    metrics_.commands_total.fetch_add(1, std::memory_order_relaxed);
    switch (command.verb) {
        case Verb::kPing: {
            if (command.args.size() > 1) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            if (command.args.empty()) {
                conn.output().append("+PONG\r\n");
            } else {
                conn.output().append(bulk_string(command.args[0]));
            }
            return Status::ok();
        }
        case Verb::kGet: {
            if (command.args.size() != 1) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            const std::optional<Entry> entry = lookup_live(command.args[0]);
            conn.output().append(entry.has_value() ? bulk_string(entry->value) : "$-1\r\n");
            return Status::ok();
        }
        case Verb::kSet: {
            if (command.args.size() < 2) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            std::int64_t ttl_ms = -1;
            bool nx = false;
            bool xx = false;
            for (std::size_t i = 2; i < command.args.size();) {
                if (equals_ignore_case(command.args[i], "NX")) {
                    nx = true;
                    ++i;
                    continue;
                }
                if (equals_ignore_case(command.args[i], "XX")) {
                    xx = true;
                    ++i;
                    continue;
                }
                const bool seconds = equals_ignore_case(command.args[i], "EX");
                const bool milliseconds = equals_ignore_case(command.args[i], "PX");
                if ((!seconds && !milliseconds) || i + 1 >= command.args.size()) {
                    conn.output().append(error_string("syntax error"));
                    return Status::ok();
                }
                std::int64_t amount = 0;
                if (!parse_int64(command.args[i + 1], &amount) || amount <= 0) {
                    conn.output().append(error_string("invalid expire time"));
                    return Status::ok();
                }
                const std::int64_t multiplier = seconds ? 1000 : 1;
                if (amount > std::numeric_limits<std::int64_t>::max() / multiplier) {
                    conn.output().append(error_string("invalid expire time"));
                    return Status::ok();
                }
                ttl_ms = amount * multiplier;
                i += 2;
            }
            if (nx && xx) {
                conn.output().append(error_string("NX and XX are mutually exclusive"));
                return Status::ok();
            }
            const bool exists = lookup_live(command.args[0], false).has_value();
            if ((nx && exists) || (xx && !exists)) {
                conn.output().append("$-1\r\n");
                return Status::ok();
            }

            const std::string& key = command.args[0];
            const std::string& value = command.args[1];
            const std::int64_t now = clock_.now_ms();
            std::int64_t expire_at = -1;
            std::int64_t expire_at_wall = -1;
            if (ttl_ms > 0) {
                if (ttl_ms > std::numeric_limits<std::int64_t>::max() - now ||
                    ttl_ms > std::numeric_limits<std::int64_t>::max() - wall_now_ms()) {
                    conn.output().append(error_string("invalid expire time"));
                    return Status::ok();
                }
                expire_at = now + ttl_ms;
                expire_at_wall = wall_now_ms() + ttl_ms;
            }
            Command record;
            record.verb = Verb::kSet;
            record.args = {key, value};
            record.ttl_ms = ttl_ms;
            record.expire_at_ms = expire_at_wall;
            const Status persist_status = persist_command(record);
            if (persist_status.is_error()) {
                conn.output().append(error_string("persistence failure"));
                return persist_status;
            }
            const Status set_status = dict_.set(key, value, expire_at, now);
            if (set_status.is_error()) {
                conn.output().append(error_string("out of memory"));
                return set_status;
            }
            evict_after_write();
            conn.output().append("+OK\r\n");
            return Status::ok();
        }
        case Verb::kDel: {
            if (command.args.empty()) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            std::vector<std::string> existing;
            existing.reserve(command.args.size());
            for (const std::string& key : command.args) {
                if (lookup_live(key, false).has_value()) {
                    existing.push_back(key);
                }
            }
            if (!existing.empty()) {
                Command record;
                record.verb = Verb::kDel;
                record.args = existing;
                const Status persist_status = persist_command(record);
                if (persist_status.is_error()) {
                    conn.output().append(error_string("persistence failure"));
                    return persist_status;
                }
                for (const std::string& key : existing) {
                    dict_.erase(key);
                }
            }
            conn.output().append(integer_string(static_cast<std::int64_t>(existing.size())));
            return Status::ok();
        }
        case Verb::kExists: {
            if (command.args.empty()) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            std::int64_t count = 0;
            for (const std::string& key : command.args) {
                if (lookup_live(key).has_value()) {
                    ++count;
                }
            }
            conn.output().append(integer_string(count));
            return Status::ok();
        }
        case Verb::kExpire: {
            if (command.args.size() != 2) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            std::int64_t seconds = 0;
            if (!parse_int64(command.args[1], &seconds)) {
                conn.output().append(error_string("value is not an integer or out of range"));
                return Status::ok();
            }
            const std::optional<Entry> entry = lookup_live(command.args[0], false);
            if (!entry.has_value()) {
                conn.output().append(integer_string(0));
                return Status::ok();
            }
            if (seconds <= 0) {
                Command record;
                record.verb = Verb::kDel;
                record.args = {command.args[0]};
                const Status persist_status = persist_command(record);
                if (persist_status.is_error()) {
                    conn.output().append(error_string("persistence failure"));
                    return persist_status;
                }
                dict_.erase(command.args[0]);
                conn.output().append(integer_string(1));
                return Status::ok();
            }
            const std::int64_t now = clock_.now_ms();
            if (seconds > (std::numeric_limits<std::int64_t>::max() - now) / 1000 ||
                seconds * 1000 > std::numeric_limits<std::int64_t>::max() - wall_now_ms()) {
                conn.output().append(error_string("invalid expire time"));
                return Status::ok();
            }
            const std::int64_t ttl_ms = seconds * 1000;
            Command record;
            record.verb = Verb::kSet;
            record.args = {command.args[0], entry->value};
            record.ttl_ms = ttl_ms;
            record.expire_at_ms = wall_now_ms() + ttl_ms;
            const Status persist_status = persist_command(record);
            if (persist_status.is_error()) {
                conn.output().append(error_string("persistence failure"));
                return persist_status;
            }
            (void)dict_.set(command.args[0], entry->value, now + ttl_ms, now);
            conn.output().append(integer_string(1));
            return Status::ok();
        }
        case Verb::kTtl: {
            if (command.args.size() != 1) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            const std::optional<Entry> entry = lookup_live(command.args[0], false);
            if (!entry.has_value()) {
                conn.output().append(integer_string(-2));
            } else if (entry->expire_at_ms < 0) {
                conn.output().append(integer_string(-1));
            } else {
                const std::int64_t remaining = entry->expire_at_ms - clock_.now_ms();
                conn.output().append(integer_string(remaining <= 0 ? 0 : (remaining + 999) / 1000));
            }
            return Status::ok();
        }
        case Verb::kIncr: {
            if (command.args.size() != 1) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            const std::string& key = command.args[0];
            const std::optional<Entry> entry = lookup_live(key, false);
            std::int64_t current = 0;
            if (entry.has_value() && !parse_int64(entry->value, &current)) {
                conn.output().append(error_string("value is not an integer or out of range"));
                return Status::ok();
            }
            if (current == std::numeric_limits<std::int64_t>::max()) {
                conn.output().append(error_string("increment or decrement would overflow"));
                return Status::ok();
            }
            const std::int64_t next = current + 1;
            const std::int64_t now = clock_.now_ms();
            Command record;
            record.verb = Verb::kSet;
            record.args = {key, std::to_string(next)};
            if (entry.has_value()) {
                if (entry->expire_at_ms >= 0) {
                    record.expire_at_ms = wall_now_ms() + (entry->expire_at_ms - now);
                }
                record.expire_at_ms = entry->expire_at_ms < 0 ? -1 : record.expire_at_ms;
            }
            const Status persist_status = persist_command(record);
            if (persist_status.is_error()) {
                conn.output().append(error_string("persistence failure"));
                return persist_status;
            }
            (void)dict_.set(key, record.args[1], entry.has_value() ? entry->expire_at_ms : -1, now);
            evict_after_write();
            conn.output().append(integer_string(next));
            return Status::ok();
        }
        case Verb::kScan: {
            if (command.args.empty()) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            std::uint64_t cursor = 0;
            if (!parse_uint64(command.args[0], &cursor)) {
                conn.output().append(error_string("invalid cursor"));
                return Status::ok();
            }
            std::size_t count = kDefaultScanCount;
            std::optional<std::string_view> pattern;
            for (std::size_t i = 1; i < command.args.size();) {
                if (equals_ignore_case(command.args[i], "COUNT") && i + 1 < command.args.size()) {
                    std::uint64_t parsed_count = 0;
                    if (!parse_uint64(command.args[i + 1], &parsed_count) || parsed_count == 0) {
                        conn.output().append(error_string("invalid COUNT"));
                        return Status::ok();
                    }
                    count = static_cast<std::size_t>(
                        std::min<std::uint64_t>(parsed_count, kMaxScanCount));
                    i += 2;
                } else if (equals_ignore_case(command.args[i], "MATCH") &&
                           i + 1 < command.args.size()) {
                    pattern = command.args[i + 1];
                    i += 2;
                } else {
                    conn.output().append(error_string("syntax error"));
                    return Status::ok();
                }
            }

            std::vector<std::string> keys;
            do {
                std::vector<std::string> batch;
                cursor = dict_.scan(cursor, count, batch);
                for (const std::string& key : batch) {
                    if (pattern.has_value() && !glob_match(*pattern, key)) {
                        continue;
                    }
                    if (lookup_live(key, false).has_value()) {
                        keys.push_back(key);
                    }
                }
            } while (cursor != 0 && keys.size() < count);

            std::string response;
            response += "*2\r\n";
            response += bulk_string(std::to_string(cursor));
            response += "*" + std::to_string(keys.size()) + "\r\n";
            for (const std::string& key : keys) {
                response += bulk_string(key);
            }
            conn.output().append(response);
            return Status::ok();
        }
        case Verb::kInfo: {
            if (command.args.size() > 1) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            if (wal_ != nullptr) {
                const persistence::WalStats stats = wal_->stats();
                metrics_.fsync_count.store(stats.fsync_count, std::memory_order_relaxed);
                metrics_.fsync_max_us.store(stats.fsync_max_us, std::memory_order_relaxed);
                metrics_.fsync_slow_count.store(stats.fsync_slow_count, std::memory_order_relaxed);
                metrics_.wal_bytes.store(stats.bytes_written, std::memory_order_relaxed);
            }
            conn.output().append(bulk_string(metrics_.render(read_rss_bytes(), dict_.size())));
            return Status::ok();
        }
        case Verb::kEcho: {
            if (command.args.size() != 1) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            conn.output().append(bulk_string(command.args[0]));
            return Status::ok();
        }
        case Verb::kDbsize: {
            if (!command.args.empty()) {
                conn.output().append(error_string("wrong number of arguments"));
                return Status::ok();
            }
            conn.output().append(integer_string(static_cast<std::int64_t>(dict_.size())));
            return Status::ok();
        }
        case Verb::kUnknown:
        default:
            conn.output().append(error_string("unknown command"));
            return Status::ok();
    }
}

}  // namespace kvcore
