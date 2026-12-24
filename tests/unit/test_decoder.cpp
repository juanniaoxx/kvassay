#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "kvcore/net/buffer.hpp"
#include "kvcore/protocol/decoder.hpp"

namespace {

using kvcore::Command;
using kvcore::Verb;
using kvcore::net::InputBuffer;
using kvcore::protocol::DecodeResult;
using kvcore::protocol::RespDecoder;

std::string encode(const std::vector<std::string_view>& parts) {
    std::string out = "*" + std::to_string(parts.size()) + "\r\n";
    for (const std::string_view part : parts) {
        out += "$" + std::to_string(part.size()) + "\r\n";
        out.append(part);
        out += "\r\n";
    }
    return out;
}

TEST(RespDecoder, EmptyInputIsIncomplete) {
    RespDecoder decoder;
    InputBuffer input;
    Command command;
    EXPECT_EQ(decoder.next(input, command), DecodeResult::kIncomplete);
}

TEST(RespDecoder, ParsesPingAndLeavesBufferEmpty) {
    RespDecoder decoder;
    InputBuffer input;
    input.append(encode({"PING"}));
    Command command;

    EXPECT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    EXPECT_EQ(command.verb, Verb::kPing);
    EXPECT_TRUE(command.args.empty());
    EXPECT_EQ(input.readable_bytes(), 0U);
}

TEST(RespDecoder, AcceptsCommandsCaseInsensitively) {
    RespDecoder decoder;
    InputBuffer input;
    input.append(encode({"gEt", "Session:42"}));
    Command command;

    EXPECT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    EXPECT_EQ(command.verb, Verb::kGet);
    EXPECT_EQ(command.args, std::vector<std::string>({"Session:42"}));
}

TEST(RespDecoder, ByteAtATimeYieldsExactlyOneCommand) {
    RespDecoder decoder;
    InputBuffer input;
    const std::string wire = encode({"SET", "k", "v"});
    Command command;

    for (std::size_t i = 0; i + 1 < wire.size(); ++i) {
        input.append(std::string_view(wire).substr(i, 1));
        EXPECT_EQ(decoder.next(input, command), DecodeResult::kIncomplete);
    }
    input.append(std::string_view(wire).substr(wire.size() - 1));
    EXPECT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    EXPECT_EQ(command.verb, Verb::kSet);
    EXPECT_EQ(command.args, std::vector<std::string>({"k", "v"}));
    EXPECT_EQ(input.readable_bytes(), 0U);
}

TEST(RespDecoder, PipelinesThreeCommandsAndKeepsPartialFourth) {
    RespDecoder decoder;
    InputBuffer input;
    const std::string partial = encode({"GET", "shared"}).substr(0, 8);
    input.append(encode({"PING"}) + encode({"SET", "a", "1"}) + encode({"GET", "a"}) + partial);

    Command command;
    EXPECT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    EXPECT_EQ(command.verb, Verb::kPing);
    EXPECT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    EXPECT_EQ(command.verb, Verb::kSet);
    EXPECT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    EXPECT_EQ(command.verb, Verb::kGet);
    EXPECT_EQ(decoder.next(input, command), DecodeResult::kIncomplete);
    EXPECT_EQ(input.readable_bytes(), partial.size());
}

TEST(RespDecoder, BulkStringMayContainCrlfAndNulBytes) {
    RespDecoder decoder;
    InputBuffer input;
    const std::string binary("\x00a\r\nb", 5);
    const std::vector<std::string_view> parts = {"SET", "binary", binary};
    input.append(encode(parts));
    Command command;

    ASSERT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    ASSERT_EQ(command.args.size(), 2U);
    EXPECT_EQ(command.args[1], binary);
}

TEST(RespDecoder, LargeBulkStringRoundTrips) {
    RespDecoder decoder;
    InputBuffer input;
    const std::string value(1024 * 1024, 'x');
    input.append(encode({"SET", "large", value}));
    Command command;

    ASSERT_EQ(decoder.next(input, command), DecodeResult::kComplete);
    ASSERT_EQ(command.args.size(), 2U);
    EXPECT_EQ(command.args[1].size(), value.size());
}

TEST(RespDecoder, RejectsInvalidFrames) {
    RespDecoder decoder;
    Command command;

    const std::vector<std::string> invalid = {
        "PING\r\n",
        "*0\r\n",
        "*-1\r\n",
        "*x\r\n",
        "*1\r\nGET\r\n",
        "*1\r\n$-1\r\n",
        "*1\r\n$3\r\nGETX\r\n",
        "*1\r\n$999999999\r\n",
    };
    for (const std::string& wire : invalid) {
        InputBuffer input;
        input.append(wire);
        EXPECT_EQ(decoder.next(input, command), DecodeResult::kError) << wire;
    }
}

TEST(RespDecoder, RejectsTooManyArguments) {
    RespDecoder decoder;
    InputBuffer input;
    input.append("*" + std::to_string(RespDecoder::kMaxArgs + 1) + "\r\n");
    Command command;
    EXPECT_EQ(decoder.next(input, command), DecodeResult::kError);
}

TEST(RespDecoder, ParsesSetExpiryOptions) {
    RespDecoder decoder;
    Command command;

    InputBuffer seconds;
    seconds.append(encode({"SET", "k", "v", "EX", "30"}));
    ASSERT_EQ(decoder.next(seconds, command), DecodeResult::kComplete);
    EXPECT_EQ(command.ttl_ms, 30000);

    InputBuffer milliseconds;
    milliseconds.append(encode({"set", "k", "v", "px", "250"}));
    ASSERT_EQ(decoder.next(milliseconds, command), DecodeResult::kComplete);
    EXPECT_EQ(command.ttl_ms, 250);
}

TEST(VerbNames, UnknownCommandsStayUnknown) {
    EXPECT_EQ(kvcore::verb_from("PING"), Verb::kPing);
    EXPECT_EQ(kvcore::verb_from("incr"), Verb::kIncr);
    EXPECT_EQ(kvcore::verb_from("echo"), Verb::kEcho);
    EXPECT_EQ(kvcore::verb_from("DBSIZE"), Verb::kDbsize);
    EXPECT_EQ(kvcore::verb_from("FLUSHALL"), Verb::kUnknown);
    EXPECT_EQ(kvcore::to_string(Verb::kGet), "GET");
    EXPECT_EQ(kvcore::to_string(Verb::kUnknown), "UNKNOWN");
}

}  // namespace
