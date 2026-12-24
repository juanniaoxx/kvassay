#include <sys/socket.h>
#include <unistd.h>

#include <cstddef>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "kvcore/net/buffer.hpp"
#include "kvcore/net/connection.hpp"
#include "kvcore/net/event_loop.hpp"

namespace {

using kvcore::net::EventLoop;
using kvcore::net::InputBuffer;

TEST(InputBuffer, ReadsUntilEofAndConsumesInOrder) {
    int sockets[2] = {-1, -1};
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets), 0);
    const std::string payload = "hello\r\nworld";
    ASSERT_EQ(::send(sockets[0], payload.data(), payload.size(), 0),
              static_cast<ssize_t>(payload.size()));
    ASSERT_EQ(::shutdown(sockets[0], SHUT_WR), 0);

    InputBuffer input;
    ASSERT_TRUE(input.read_from(sockets[1]).is_ok());
    EXPECT_TRUE(input.eof());
    EXPECT_EQ(input.data(), payload);
    input.consume(7);
    EXPECT_EQ(input.data(), "world");
    input.consume(input.readable_bytes());
    EXPECT_TRUE(input.data().empty());
    EXPECT_EQ(input.readable_bytes(), 0U);

    ::close(sockets[0]);
    ::close(sockets[1]);
}

TEST(EventLoop, RunsTimerAndStops) {
    EventLoop loop;
    bool fired = false;
    loop.run_after(5, [&]() {
        fired = true;
        loop.stop();
    });
    loop.run();
    EXPECT_TRUE(fired);
}

TEST(EventLoop, CancelledTimerDoesNotRun) {
    EventLoop loop;
    bool cancelled_fired = false;
    const std::uint64_t id = loop.run_after(1, [&]() {
        cancelled_fired = true;
    });
    loop.cancel(id);
    loop.run_after(5, [&]() {
        loop.stop();
    });
    loop.run();
    EXPECT_FALSE(cancelled_fired);
}

TEST(Connection, DecodesCommandAndFlushesReply) {
    EventLoop loop;
    int sockets[2] = {-1, -1};
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, sockets), 0);

    kvcore::net::Connection connection(
        loop, sockets[0], [&](kvcore::net::Connection& conn, const kvcore::Command& command) {
            EXPECT_EQ(command.verb, kvcore::Verb::kPing);
            conn.output().append("+PONG\r\n");
            loop.stop();
        });
    ASSERT_FALSE(connection.closed());

    const std::string request = "*1\r\n$4\r\nPING\r\n";
    ASSERT_EQ(::send(sockets[1], request.data(), request.size(), 0),
              static_cast<ssize_t>(request.size()));
    loop.run();

    char reply[7] = {};
    const ssize_t received = ::recv(sockets[1], reply, sizeof(reply), 0);
    EXPECT_EQ(received, 7);
    EXPECT_EQ(std::string_view(reply, 7), "+PONG\r\n");

    connection.close();
    ::close(sockets[1]);
}

}  // namespace
