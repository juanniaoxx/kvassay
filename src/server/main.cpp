#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "kvcore/base/clock.hpp"
#include "kvcore/server/server.hpp"

namespace {

void print_usage(const char* argv0) {
  std::fprintf(stderr, "usage: %s [--host ADDR] [--port PORT]\n", argv0);
  std::fprintf(stderr, "  --host  bind address, default 127.0.0.1\n");
  std::fprintf(stderr, "          容器里要让宿主连进来必须用 0.0.0.0\n");
  std::fprintf(stderr, "  --port  listen port, default 6380\n");
}

}  // namespace

int main(int argc, char** argv) {
  kvcore::ServerOptions options;

  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
      options.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
    } else if (std::strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
      options.host = argv[++i];
    } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
      print_usage(argv[0]);
      return 0;
    } else {
      print_usage(argv[0]);
      return 2;
    }
  }

  kvcore::SteadyClock clock;
  kvcore::Server server(options, clock);

  const kvcore::Status st = server.start();
  if (st.is_error()) {
    std::fprintf(stderr, "kvcore-server: start failed: %s\n", std::string(st.message()).c_str());
    return 1;
  }
  return server.run();
}
