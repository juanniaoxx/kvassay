#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "kvcore/base/clock.hpp"
#include "kvcore/metrics/metrics.hpp"
#include "kvcore/net/acceptor.hpp"
#include "kvcore/net/connection.hpp"
#include "kvcore/net/event_loop.hpp"
#include "kvcore/persistence/segment.hpp"
#include "kvcore/persistence/wal.hpp"
#include "kvcore/storage/dict.hpp"
#include "kvcore/storage/evict.hpp"
#include "kvcore/storage/expire.hpp"

namespace kvcore {

struct ServerOptions {
    std::string host = "127.0.0.1";
    std::uint16_t port = 6380;
    std::size_t max_memory_bytes = 4UL * 1024 * 1024 * 1024;
    bool enable_persistence = true;
    persistence::WalOptions wal;
};

/// 业务层：把 core 的组件拼起来，负责命令分发与生命周期。
class Server {
public:
    Server(ServerOptions options, Clock& clock);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    Status start();
    int run();
    void stop() noexcept;

    /// 绑定端口 0 时返回内核分配的真实监听端口。
    [[nodiscard]] std::uint16_t port() const noexcept {
        return acceptor_.local_port();
    }

private:
    Status dispatch(net::Connection& conn, const Command& cmd);
    Status persist_command(const Command& cmd);
    void on_cron();
    void on_accept(int fd);
    [[nodiscard]] std::optional<Entry> lookup_live(std::string_view key, bool touch = true);
    void apply_replayed_command(const Command& cmd);
    void expire_and_evict();
    void evict_after_write();

    ServerOptions options_;
    Clock& clock_;
    net::EventLoop loop_;
    std::unordered_map<std::uint64_t, std::unique_ptr<net::Connection>> connections_;
    std::uint64_t next_connection_id_ = 1;
    net::Acceptor acceptor_;
    Dict dict_;
    Expirer expirer_;
    LruEvictor evictor_;
    metrics::Metrics metrics_;
    std::unique_ptr<persistence::SegmentManager> segment_manager_;
    std::unique_ptr<persistence::Wal> wal_;
    bool started_ = false;
    bool stopping_ = false;
};

}  // namespace kvcore
