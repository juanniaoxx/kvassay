#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "kvcore/base/clock.hpp"
#include "kvcore/net/acceptor.hpp"
#include "kvcore/net/connection.hpp"
#include "kvcore/net/event_loop.hpp"
#include "kvcore/metrics/metrics.hpp"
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

 private:
  Status dispatch(net::Connection& conn, const Command& cmd);
  void on_cron();

  ServerOptions options_;
  Clock& clock_;
  net::EventLoop loop_;
  net::Acceptor acceptor_;
  Dict dict_;
  Expirer expirer_;
  LruEvictor evictor_;
  metrics::Metrics metrics_;
};

}  // namespace kvcore
