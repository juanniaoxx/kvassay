#include "kvcore/server/server.hpp"

#include <utility>

namespace kvcore {

Server::Server(ServerOptions options, Clock& clock)
    : options_(std::move(options)),
      clock_(clock),
      loop_(),
      // 这里能用 options_ 是因为成员按声明顺序初始化：options_ 在 acceptor_ 之前。
      acceptor_(loop_, options_.host, options_.port),
      dict_(),
      expirer_(dict_, clock_),
      evictor_(dict_, clock_, options_.max_memory_bytes),
      metrics_() {}

Server::~Server() = default;

Status Server::start() {
  const Status st = acceptor_.listen();
  if (st.is_error()) {
    return st;
  }
  // TODO(P0 Step 2): acceptor_.start([this](int fd) { ... 建 Connection ... });
  return Status::ok();
}

int Server::run() {
  loop_.run();
  return 0;
}

// TODO(P1): Status Server::dispatch(net::Connection& conn, const Command& cmd)
// TODO(P2): void Server::on_cron()

}  // namespace kvcore
