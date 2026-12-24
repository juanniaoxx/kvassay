#include <charconv>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

#include "kvcore/base/clock.hpp"
#include "kvcore/server/server.hpp"

namespace {

template <typename T>
bool parse_unsigned(std::string_view text, T* value) {
    if (text.empty()) {
        return false;
    }
    const auto [ptr, error] = std::from_chars(text.data(), text.data() + text.size(), *value);
    return error == std::errc{} && ptr == text.data() + text.size();
}

void print_usage(const char* argv0) {
    std::fprintf(stderr,
                 "usage: %s [options]\n"
                 "  --host ADDR                bind address (default: 127.0.0.1)\n"
                 "  --port PORT                listen port, 0 picks a free port (default: 6380)\n"
                 "  --maxmemory BYTES          in-memory key/value budget; 0 is unlimited\n"
                 "  --dir PATH                 persistent data directory\n"
                 "  --no-persistence           run as a cache without WAL\n"
                 "  --segment-bytes BYTES      WAL segment roll size\n"
                 "  --commit-batch N           records per group commit\n"
                 "  --commit-interval-us N     maximum group commit delay in microseconds\n"
                 "  --help, -h                 show this help\n",
                 argv0);
}

}  // namespace

int main(int argc, char** argv) {
    kvcore::ServerOptions options;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            std::uint64_t port = 0;
            if (!parse_unsigned(argv[++i], &port) || port > 65535) {
                std::fputs("kvcore-server: invalid value for --port\n", stderr);
                return 2;
            }
            options.port = static_cast<std::uint16_t>(port);
        } else if (arg == "--host" && i + 1 < argc) {
            options.host = argv[++i];
        } else if (arg == "--maxmemory" && i + 1 < argc) {
            std::uint64_t bytes = 0;
            if (!parse_unsigned(argv[++i], &bytes) ||
                bytes > std::numeric_limits<std::size_t>::max()) {
                std::fputs("kvcore-server: invalid value for --maxmemory\n", stderr);
                return 2;
            }
            options.max_memory_bytes = static_cast<std::size_t>(bytes);
        } else if (arg == "--dir" && i + 1 < argc) {
            options.wal.dir = argv[++i];
        } else if (arg == "--no-persistence") {
            options.enable_persistence = false;
        } else if (arg == "--segment-bytes" && i + 1 < argc) {
            std::uint64_t bytes = 0;
            if (!parse_unsigned(argv[++i], &bytes) || bytes == 0 ||
                bytes > std::numeric_limits<std::size_t>::max()) {
                std::fputs("kvcore-server: invalid value for --segment-bytes\n", stderr);
                return 2;
            }
            options.wal.segment_bytes = static_cast<std::size_t>(bytes);
        } else if (arg == "--commit-batch" && i + 1 < argc) {
            std::uint64_t batch = 0;
            if (!parse_unsigned(argv[++i], &batch) || batch == 0 ||
                batch > std::numeric_limits<std::size_t>::max()) {
                std::fputs("kvcore-server: invalid value for --commit-batch\n", stderr);
                return 2;
            }
            options.wal.commit_batch = static_cast<std::size_t>(batch);
        } else if (arg == "--commit-interval-us" && i + 1 < argc) {
            std::int64_t interval = 0;
            const std::string_view value = argv[++i];
            const auto [ptr, error] =
                std::from_chars(value.data(), value.data() + value.size(), interval);
            if (error != std::errc{} || ptr != value.data() + value.size() || interval < 0) {
                std::fputs("kvcore-server: invalid value for --commit-interval-us\n", stderr);
                return 2;
            }
            options.wal.commit_interval_us = interval;
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else {
            print_usage(argv[0]);
            return 2;
        }
    }

    // The send path uses MSG_NOSIGNAL, and a closed peer must never terminate
    // the process before its connection is cleaned up.
    std::signal(SIGPIPE, SIG_IGN);

    kvcore::SteadyClock clock;
    kvcore::Server server(options, clock);

    const kvcore::Status status = server.start();
    if (status.is_error()) {
        std::fprintf(stderr, "kvcore-server: start failed: %.*s\n",
                     static_cast<int>(status.message().size()), status.message().data());
        return 1;
    }
    std::fprintf(stderr, "kvcore-server listening on %s:%u (persistence=%s, dir=%s)\n",
                 options.host.c_str(), static_cast<unsigned>(server.port()),
                 options.enable_persistence ? "on" : "off", options.wal.dir.c_str());
    std::fflush(stderr);
    return server.run();
}
