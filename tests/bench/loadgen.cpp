#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "kvcore/net/buffer.hpp"

namespace {

using kvcore::net::InputBuffer;

struct Options {
    std::string host = "127.0.0.1";
    std::uint16_t port = 6380;
    std::size_t connections = 8;
    std::size_t pipeline = 16;
    std::uint64_t rate = 50000;
    std::uint64_t duration_ms = 10000;
    std::size_t value_size = 64;
    std::size_t keyspace = 100000;
    std::string workload = "set";
    std::string distribution = "uniform";
    double zipf_skew = 1.0;
    std::uint64_t seed = 42;
    std::int64_t ttl_ms = 0;
    double ttl_fraction = 1.0;
};

struct Token {
    std::uint64_t intended_ns;
    std::size_t key;
};

struct Connection {
    int fd = -1;
    InputBuffer input;
    std::string output;
    std::size_t output_pos = 0;
    std::deque<std::uint64_t> outstanding;
    bool want_out = false;
    bool dead = false;
};

enum class ParseResult { kMore, kDone, kBad };

struct ReplyParse {
    ParseResult result = ParseResult::kMore;
    bool is_error = false;
};

std::uint64_t now_ns() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool parse_unsigned(std::string_view text, std::uint64_t* value) {
    if (text.empty()) {
        return false;
    }
    const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), *value);
    return error == std::errc{} && ptr == text.data() + text.size();
}

bool parse_double(std::string_view text, double* value) {
    std::string copy(text);
    char* end = nullptr;
    errno = 0;
    const double parsed = std::strtod(copy.c_str(), &end);
    if (errno != 0 || end != copy.c_str() + copy.size() || !std::isfinite(parsed)) {
        return false;
    }
    *value = parsed;
    return true;
}

void print_usage(const char* argv0) {
    std::fprintf(stderr,
                 "usage: %s [options]\n"
                 "  --host ADDR             server address (default 127.0.0.1)\n"
                 "  --port PORT             server port (default 6380)\n"
                 "  --connections N         TCP connections (default 8)\n"
                 "  --pipeline N            max in-flight requests per connection (default 16)\n"
                 "  --rate N                total offered requests/second (default 50000)\n"
                 "  --duration-ms N         measured window in milliseconds (default 10000)\n"
                 "  --value-size N          SET value size in bytes (default 64)\n"
                 "  --keyspace N            number of keys (default 100000)\n"
                 "  --workload NAME         set, get or ping (default set)\n"
                 "  --distribution NAME     uniform or zipf (default uniform)\n"
                 "  --zipf-skew X           Zipf exponent for --distribution zipf\n"
                 "  --seed N                deterministic key-distribution seed\n"
                 "  --ttl-ms N              add PX expiry to SET workload (default 0)\n"
                 "  --ttl-fraction X        fraction of keys that receive that expiry (default 1)\n"
                 "  --help, -h              show this help\n",
                 argv0);
}

bool parse_options(int argc, char** argv, Options* options) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto next_value = [&](std::uint64_t* value) {
            return arg.size() > 0 && i + 1 < argc && parse_unsigned(argv[++i], value);
        };
        std::uint64_t value = 0;
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            std::exit(0);
        } else if (arg == "--host" && i + 1 < argc) {
            options->host = argv[++i];
        } else if (arg == "--port" && next_value(&value) && value <= 65535) {
            options->port = static_cast<std::uint16_t>(value);
        } else if ((arg == "--connections" || arg == "-c") && next_value(&value) && value > 0) {
            options->connections = static_cast<std::size_t>(value);
        } else if ((arg == "--pipeline" || arg == "-p") && next_value(&value) && value > 0) {
            options->pipeline = static_cast<std::size_t>(value);
        } else if (arg == "--rate" && next_value(&value) && value > 0) {
            options->rate = value;
        } else if (arg == "--duration-ms" && next_value(&value) && value > 0) {
            options->duration_ms = value;
        } else if (arg == "--value-size" && next_value(&value)) {
            options->value_size = static_cast<std::size_t>(value);
        } else if (arg == "--keyspace" && next_value(&value) && value > 0) {
            options->keyspace = static_cast<std::size_t>(value);
        } else if (arg == "--workload" && i + 1 < argc) {
            options->workload = argv[++i];
        } else if (arg == "--distribution" && i + 1 < argc) {
            options->distribution = argv[++i];
        } else if (arg == "--zipf-skew" && i + 1 < argc) {
            if (!parse_double(argv[++i], &options->zipf_skew) || options->zipf_skew <= 0) {
                return false;
            }
        } else if (arg == "--seed" && next_value(&value)) {
            options->seed = value;
        } else if (arg == "--ttl-ms" && next_value(&value) &&
                   value <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            options->ttl_ms = static_cast<std::int64_t>(value);
        } else if (arg == "--ttl-fraction" && i + 1 < argc) {
            if (!parse_double(argv[++i], &options->ttl_fraction) || options->ttl_fraction < 0.0 ||
                options->ttl_fraction > 1.0) {
                return false;
            }
        } else {
            print_usage(argv[0]);
            return false;
        }
    }
    if (options->workload != "set" && options->workload != "get" && options->workload != "ping") {
        std::fprintf(stderr, "unsupported workload: %s\n", options->workload.c_str());
        return false;
    }
    if (options->distribution != "uniform" && options->distribution != "zipf") {
        std::fprintf(stderr, "unsupported distribution: %s\n", options->distribution.c_str());
        return false;
    }
    return true;
}

void append_array_header(std::string& out, std::size_t count) {
    out += "*" + std::to_string(count) + "\r\n";
}

void append_bulk(std::string& out, std::string_view value) {
    out += "$" + std::to_string(value.size()) + "\r\n";
    out.append(value);
    out += "\r\n";
}

std::string command_for(const Options& options, std::size_t key, std::string_view value,
                        std::int64_t ttl_ms = -1) {
    std::string command;
    if (options.workload == "ping") {
        return "*1\r\n$4\r\nPING\r\n";
    }
    const std::string key_name = "bench:" + std::to_string(key);
    if (options.workload == "get") {
        append_array_header(command, 2);
        append_bulk(command, "GET");
        append_bulk(command, key_name);
        return command;
    }
    if (ttl_ms < 0) {
        ttl_ms = options.ttl_ms;
    }
    if (ttl_ms <= 0) {
        append_array_header(command, 3);
        append_bulk(command, "SET");
        append_bulk(command, key_name);
        append_bulk(command, value);
        return command;
    }
    append_array_header(command, 5);
    append_bulk(command, "SET");
    append_bulk(command, key_name);
    append_bulk(command, value);
    append_bulk(command, "PX");
    append_bulk(command, std::to_string(ttl_ms));
    return command;
}

ReplyParse parse_reply(InputBuffer& input) {
    const std::string_view data = input.data();
    if (data.empty()) {
        return {};
    }
    const char type = data.front();
    if (type == '+' || type == '-' || type == ':') {
        const std::size_t line_end = data.find("\r\n");
        if (line_end == std::string_view::npos) {
            return {};
        }
        input.consume(line_end + 2);
        return {ParseResult::kDone, type == '-'};
    }
    if (type != '$') {
        return {ParseResult::kBad, true};
    }
    const std::size_t line_end = data.find("\r\n");
    if (line_end == std::string_view::npos) {
        return {};
    }
    std::uint64_t length = 0;
    const std::string_view number = data.substr(1, line_end - 1);
    bool valid = false;
    if (!number.empty() && number.front() == '-') {
        valid = number == "-1";
        length = valid ? 0 : 0;
    } else {
        valid = parse_unsigned(number, &length);
    }
    if (!valid) {
        return {ParseResult::kBad, true};
    }
    if (number == "-1") {
        input.consume(line_end + 2);
        return {ParseResult::kDone, false};
    }
    if (length > std::numeric_limits<std::size_t>::max()) {
        return {ParseResult::kBad, true};
    }
    const std::size_t total = line_end + 2 + static_cast<std::size_t>(length) + 2;
    if (data.size() < total) {
        return {};
    }
    if (data[total - 2] != '\r' || data[total - 1] != '\n') {
        return {ParseResult::kBad, true};
    }
    input.consume(total);
    return {ParseResult::kDone, false};
}

int connect_socket(const Options& options) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(options.port);
    if (::inet_pton(AF_INET, options.host.c_str(), &address.sin_addr) != 1) {
        ::close(fd);
        return -1;
    }
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(fd);
        return -1;
    }
    const int one = 1;
    (void)::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

bool make_nonblocking(int fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void set_interest(int epoll_fd, int fd, bool want_read, bool want_write) {
    epoll_event event{};
    event.events = (want_read ? EPOLLIN : 0U) | (want_write ? EPOLLOUT : 0U) |
                   static_cast<std::uint32_t>(EPOLLRDHUP);
    event.data.fd = fd;
    (void)::epoll_ctl(epoll_fd, EPOLL_CTL_MOD, fd, &event);
}

bool send_all_blocking(int fd, std::string_view bytes) {
    std::size_t sent = 0;
    while (sent < bytes.size()) {
        const ssize_t n = ::send(fd, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

bool prefill_get_keys(const Options& options, std::string_view value) {
    constexpr std::size_t kBatch = 256;
    const int fd = connect_socket(options);
    if (fd < 0) {
        std::fprintf(stderr, "loadgen: prefill connect failed\n");
        return false;
    }
    std::string batch;
    InputBuffer replies;
    std::size_t remaining = options.keyspace;
    std::size_t next_key = 0;
    Options set_options = options;
    set_options.workload = "set";
    set_options.ttl_ms = 0;
    while (remaining > 0) {
        const std::size_t count = std::min(kBatch, remaining);
        batch.clear();
        for (std::size_t i = 0; i < count; ++i) {
            batch += command_for(set_options, next_key++, value);
        }
        if (!send_all_blocking(fd, batch)) {
            ::close(fd);
            std::fprintf(stderr, "loadgen: prefill send failed\n");
            return false;
        }
        std::size_t received = 0;
        while (received < count) {
            pollfd descriptor{};
            descriptor.fd = fd;
            descriptor.events = POLLIN;
            const int ready = ::poll(&descriptor, 1, 10000);
            if (ready <= 0) {
                ::close(fd);
                std::fprintf(stderr, "loadgen: prefill reply timed out\n");
                return false;
            }
            char chunk[64 * 1024];
            const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
            if (n <= 0) {
                ::close(fd);
                std::fprintf(stderr, "loadgen: prefill connection closed\n");
                return false;
            }
            replies.append(std::string_view(chunk, static_cast<std::size_t>(n)));
            for (;;) {
                const ReplyParse parsed = parse_reply(replies);
                if (parsed.result == ParseResult::kMore) {
                    break;
                }
                if (parsed.result == ParseResult::kBad || parsed.is_error) {
                    ::close(fd);
                    std::fprintf(stderr, "loadgen: prefill received an error reply\n");
                    return false;
                }
                ++received;
            }
        }
        remaining -= count;
    }
    ::close(fd);
    return true;
}

class KeyDistribution {
public:
    explicit KeyDistribution(const Options& options) : options_(options) {
        if (options.distribution == "zipf") {
            cdf_.resize(options.keyspace);
            double total = 0.0;
            for (std::size_t i = 0; i < options.keyspace; ++i) {
                total += 1.0 / std::pow(static_cast<double>(i + 1), options.zipf_skew);
                cdf_[i] = total;
            }
            for (double& value : cdf_) {
                value /= total;
            }
        }
    }

    std::size_t next(std::uint64_t sequence) {
        if (cdf_.empty()) {
            return static_cast<std::size_t>(sequence % options_.keyspace);
        }
        state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
        const double draw = static_cast<double>(state_ >> 11) * (1.0 / 9007199254740992.0);
        const auto it = std::lower_bound(cdf_.begin(), cdf_.end(), draw);
        const auto index = static_cast<std::size_t>(std::distance(cdf_.begin(), it));
        return std::min(index, options_.keyspace - 1);
    }

private:
    const Options& options_;
    std::vector<double> cdf_;
    std::uint64_t state_ = 0x4B56434F4B56434FULL;
};

std::uint64_t percentile(const std::vector<std::uint64_t>& sorted, double fraction) {
    if (sorted.empty()) {
        return 0;
    }
    const auto index =
        static_cast<std::size_t>(std::ceil(fraction * static_cast<double>(sorted.size()))) - 1;
    return sorted[std::min(index, sorted.size() - 1)];
}

void print_result(const Options& options, std::uint64_t target, std::uint64_t completed,
                  std::uint64_t errors, double elapsed_s,
                  const std::vector<std::uint64_t>& latencies_ns) {
    std::vector<std::uint64_t> sorted = latencies_ns;
    std::sort(sorted.begin(), sorted.end());
    const auto to_us = [](std::uint64_t ns) {
        return static_cast<double>(ns) / 1000.0;
    };
    const double mean_us =
        sorted.empty() ? 0.0
                       : static_cast<double>(std::accumulate(sorted.begin(), sorted.end(), 0ULL)) /
                             static_cast<double>(sorted.size()) / 1000.0;
    std::cout << std::fixed << std::setprecision(3) << "{\"connections\":" << options.connections
              << ",\"pipeline\":" << options.pipeline << ",\"offered_rate\":" << options.rate
              << ",\"duration_ms\":" << options.duration_ms << ",\"target_requests\":" << target
              << ",\"completed\":" << completed << ",\"errors\":" << errors
              << ",\"elapsed_s\":" << elapsed_s
              << ",\"qps\":" << (elapsed_s > 0.0 ? static_cast<double>(completed) / elapsed_s : 0.0)
              << ",\"latency_us\":{\"min\":" << to_us(sorted.empty() ? 0 : sorted.front())
              << ",\"mean\":" << mean_us << ",\"p50\":" << to_us(percentile(sorted, 0.50))
              << ",\"p90\":" << to_us(percentile(sorted, 0.90))
              << ",\"p99\":" << to_us(percentile(sorted, 0.99))
              << ",\"p999\":" << to_us(percentile(sorted, 0.999))
              << ",\"max\":" << to_us(sorted.empty() ? 0 : sorted.back()) << "}"
              << ",\"workload\":\"" << options.workload << "\""
              << ",\"value_size\":" << options.value_size << ",\"keyspace\":" << options.keyspace
              << ",\"distribution\":\"" << options.distribution << "\""
              << ",\"ttl_ms\":" << options.ttl_ms << ",\"ttl_fraction\":" << options.ttl_fraction
              << "}\n";
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    if (!parse_options(argc, argv, &options)) {
        return 2;
    }

    const std::string value(options.value_size, 'x');
    std::vector<std::string> commands;
    if (options.workload == "ping") {
        commands.push_back(command_for(options, 0, value));
    } else {
        commands.reserve(options.keyspace);
        const std::size_t ttl_keys = static_cast<std::size_t>(
            std::floor(static_cast<double>(options.keyspace) * options.ttl_fraction));
        for (std::size_t key = 0; key < options.keyspace; ++key) {
            const std::int64_t ttl_ms = key < ttl_keys ? options.ttl_ms : 0;
            commands.push_back(command_for(options, key, value, ttl_ms));
        }
    }

    if (options.workload == "get" && !prefill_get_keys(options, value)) {
        return 1;
    }

    const int epoll_fd = ::epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd < 0) {
        std::perror("epoll_create1");
        return 1;
    }
    std::vector<Connection> connections;
    connections.reserve(options.connections);
    for (std::size_t i = 0; i < options.connections; ++i) {
        const int fd = connect_socket(options);
        if (fd < 0 || !make_nonblocking(fd)) {
            std::fprintf(stderr, "loadgen: could not connect to %s:%u\n", options.host.c_str(),
                         static_cast<unsigned>(options.port));
            if (fd >= 0) {
                ::close(fd);
            }
            ::close(epoll_fd);
            return 1;
        }
        epoll_event event{};
        event.events = EPOLLIN;
        event.data.fd = fd;
        if (::epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &event) != 0) {
            ::close(fd);
            ::close(epoll_fd);
            return 1;
        }
        Connection connection;
        connection.fd = fd;
        connections.push_back(std::move(connection));
    }

    const long double requested = static_cast<long double>(options.rate) *
                                  static_cast<long double>(options.duration_ms) / 1000.0L;
    if (requested > static_cast<long double>(std::numeric_limits<std::uint64_t>::max())) {
        std::fprintf(stderr, "loadgen: requested request count is too large\n");
        return 1;
    }
    const std::uint64_t target = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(requested));
    const std::uint64_t start_ns = now_ns() + 200000000ULL;
    const std::uint64_t end_ns = start_ns + options.duration_ms * 1000000ULL;
    const std::uint64_t drain_deadline_ns =
        end_ns + std::max<std::uint64_t>(30000000000ULL, options.duration_ms * 3000000ULL);
    const std::uint64_t interval_whole = 1000000000ULL / options.rate;
    const std::uint64_t interval_remainder = 1000000000ULL % options.rate;
    std::uint64_t next_intended_ns = start_ns;
    std::uint64_t remainder_accumulator = 0;
    std::uint64_t generated = 0;

    KeyDistribution distribution(options);
    std::deque<Token> pending;
    std::vector<std::uint64_t> latencies_ns;
    latencies_ns.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(target, 4000000ULL)));
    std::uint64_t completed = 0;
    std::uint64_t errors = 0;
    std::uint64_t last_completion_ns = start_ns;
    std::size_t next_connection = 0;
    bool timed_out = false;

    auto flush_connection = [&](Connection& connection) {
        while (connection.output_pos < connection.output.size()) {
            const ssize_t n =
                ::send(connection.fd, connection.output.data() + connection.output_pos,
                       connection.output.size() - connection.output_pos, MSG_NOSIGNAL);
            if (n > 0) {
                connection.output_pos += static_cast<std::size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            }
            ++errors;
            connection.want_out = false;
            set_interest(epoll_fd, connection.fd, true, false);
            return;
        }
        if (connection.output_pos >= connection.output.size()) {
            connection.output.clear();
            connection.output_pos = 0;
        }
        const bool want = connection.output_pos < connection.output.size();
        if (want != connection.want_out) {
            connection.want_out = want;
            set_interest(epoll_fd, connection.fd, true, want);
        }
    };

    auto pump = [&]() {
        bool assigned = true;
        while (!pending.empty() && assigned) {
            assigned = false;
            for (std::size_t attempt = 0; attempt < connections.size(); ++attempt) {
                Connection& connection = connections[next_connection];
                next_connection = (next_connection + 1) % connections.size();
                if (connection.dead || connection.outstanding.size() >= options.pipeline) {
                    continue;
                }
                const Token token = pending.front();
                pending.pop_front();
                connection.output.append(commands[token.key]);
                connection.outstanding.push_back(token.intended_ns);
                assigned = true;
                break;
            }
        }
        for (Connection& connection : connections) {
            flush_connection(connection);
        }
    };

    std::vector<epoll_event> events(connections.size());
    bool running = true;
    while (running) {
        const std::uint64_t current = now_ns();
        while (generated < target && next_intended_ns <= current) {
            pending.push_back(Token{next_intended_ns, distribution.next(generated)});
            ++generated;
            next_intended_ns += interval_whole;
            remainder_accumulator += interval_remainder;
            if (remainder_accumulator >= options.rate) {
                next_intended_ns += 1;
                remainder_accumulator -= options.rate;
            }
        }
        pump();

        bool all_done = generated >= target && pending.empty();
        for (const Connection& connection : connections) {
            if (!connection.dead &&
                (!connection.outstanding.empty() || !connection.output.empty())) {
                all_done = false;
                break;
            }
        }
        if (all_done) {
            break;
        }
        if (current > drain_deadline_ns) {
            timed_out = true;
            break;
        }
        if (std::all_of(connections.begin(), connections.end(), [](const Connection& connection) {
                return connection.dead;
            })) {
            ++errors;
            break;
        }

        std::int64_t timeout_ms = 50;
        if (generated < target && next_intended_ns > current) {
            const std::uint64_t delta = next_intended_ns - current;
            timeout_ms = static_cast<std::int64_t>(
                std::min<std::uint64_t>((delta + 999999ULL) / 1000000ULL, 50ULL));
        } else if (generated < target) {
            timeout_ms = 0;
        }

        const int ready = ::epoll_wait(epoll_fd, events.data(), static_cast<int>(events.size()),
                                       static_cast<int>(timeout_ms));
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            std::perror("epoll_wait");
            running = false;
            break;
        }

        for (int index = 0; index < ready; ++index) {
            Connection* found = nullptr;
            for (Connection& connection : connections) {
                if (connection.fd == events[static_cast<std::size_t>(index)].data.fd) {
                    found = &connection;
                    break;
                }
            }
            if (found == nullptr) {
                continue;
            }
            const std::uint32_t flags = events[static_cast<std::size_t>(index)].events;
            if ((flags & (EPOLLIN | EPOLLRDHUP | EPOLLHUP)) != 0) {
                const kvcore::Status status = found->input.read_from(found->fd);
                if (status.is_error() || found->input.eof()) {
                    ++errors;
                    found->dead = true;
                    (void)::epoll_ctl(epoll_fd, EPOLL_CTL_DEL, found->fd, nullptr);
                    ::close(found->fd);
                    found->fd = -1;
                    found->outstanding.clear();
                    found->output.clear();
                    found->output_pos = 0;
                    continue;
                }
                for (;;) {
                    const ReplyParse parsed = parse_reply(found->input);
                    if (parsed.result == ParseResult::kMore) {
                        break;
                    }
                    if (parsed.result == ParseResult::kBad) {
                        ++errors;
                        break;
                    }
                    if (!found->outstanding.empty()) {
                        const std::uint64_t intended = found->outstanding.front();
                        found->outstanding.pop_front();
                        const std::uint64_t finished = now_ns();
                        latencies_ns.push_back(finished > intended ? finished - intended : 0);
                        ++completed;
                        last_completion_ns = finished;
                    }
                    if (parsed.is_error) {
                        ++errors;
                    }
                }
            }
            if ((flags & EPOLLOUT) != 0) {
                flush_connection(*found);
            }
            if ((flags & EPOLLERR) != 0) {
                ++errors;
            }
        }
    }

    for (Connection& connection : connections) {
        ::close(connection.fd);
    }
    ::close(epoll_fd);

    const double elapsed_s =
        static_cast<double>(last_completion_ns > start_ns ? last_completion_ns - start_ns : 0) /
        1e9;
    print_result(options, target, completed, errors, elapsed_s, latencies_ns);
    if (timed_out || errors != 0 || completed != target) {
        std::fprintf(
            stderr, "loadgen: target=%llu completed=%llu errors=%llu%s\n",
            static_cast<unsigned long long>(target), static_cast<unsigned long long>(completed),
            static_cast<unsigned long long>(errors), timed_out ? " (drain deadline exceeded)" : "");
        return 1;
    }
    return 0;
}
