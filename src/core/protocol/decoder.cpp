#include "kvcore/protocol/decoder.hpp"

#include <charconv>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace kvcore::protocol {

namespace {

constexpr std::size_t kMaxHeaderChars = 128;

struct IntegerParse {
    bool ok = false;
    std::int64_t value = 0;
};

IntegerParse parse_integer(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    IntegerParse result;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, result.value);
    result.ok = ec == std::errc{} && ptr == end;
    return result;
}

// Reads a CRLF-terminated line without copying it. `next` points past the CRLF.
struct LineParse {
    bool complete = false;
    bool crlf = false;
    std::string_view line;
    std::size_t next = 0;
};

LineParse parse_line(std::string_view data, std::size_t start) {
    LineParse result;
    const std::size_t cr = data.find('\r', start);
    if (cr == std::string_view::npos) {
        if (data.size() - start > kMaxHeaderChars) {
            result.complete = true;
        }
        return result;
    }
    if (cr - start > kMaxHeaderChars) {
        result.complete = true;
        return result;
    }
    if (cr == data.size() - 1) {
        return result;
    }
    result.complete = true;
    if (data[cr + 1] != '\n') {
        return result;
    }
    result.crlf = true;
    result.line = data.substr(start, cr - start);
    result.next = cr + 2;
    return result;
}

bool equals_ignore_case(std::string_view lhs, std::string_view rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        const auto left = static_cast<unsigned char>(lhs[i]);
        const auto right = static_cast<unsigned char>(rhs[i]);
        const auto lower_left = (left >= 'A' && left <= 'Z') ? left + ('a' - 'A') : left;
        const auto lower_right = (right >= 'A' && right <= 'Z') ? right + ('a' - 'A') : right;
        if (lower_left != lower_right) {
            return false;
        }
    }
    return true;
}

}  // namespace

DecodeResult RespDecoder::next(net::InputBuffer& in, Command& out) {
    // redis-cli --pipe separates the payload from its trailing ECHO sentinel
    // with an empty line. Redis ignores empty inline requests, so do the same.
    while (!in.data().empty() && (in.data().front() == '\r' || in.data().front() == '\n')) {
        in.consume(1);
    }
    const std::string_view data = in.data();
    if (data.empty()) {
        return DecodeResult::kIncomplete;
    }
    if (data.front() != '*') {
        return DecodeResult::kError;
    }

    const LineParse count_line = parse_line(data, 1);
    if (!count_line.complete) {
        return DecodeResult::kIncomplete;
    }
    if (!count_line.crlf) {
        return DecodeResult::kError;
    }
    const IntegerParse count = parse_integer(count_line.line);
    if (!count.ok || count.value <= 0 || static_cast<std::uint64_t>(count.value) > kMaxArgs) {
        return DecodeResult::kError;
    }

    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(count.value));
    std::size_t pos = count_line.next;
    for (std::int64_t i = 0; i < count.value; ++i) {
        if (pos >= data.size()) {
            return DecodeResult::kIncomplete;
        }
        if (data[pos] != '$') {
            return DecodeResult::kError;
        }
        const LineParse length_line = parse_line(data, pos + 1);
        if (!length_line.complete) {
            return DecodeResult::kIncomplete;
        }
        if (!length_line.crlf) {
            return DecodeResult::kError;
        }
        const IntegerParse length = parse_integer(length_line.line);
        if (!length.ok || length.value < 0 ||
            static_cast<std::uint64_t>(length.value) > kMaxBulkLen) {
            return DecodeResult::kError;
        }

        pos = length_line.next;
        const auto bulk_size = static_cast<std::size_t>(length.value);
        // Reserve room for both trailing bytes before subtracting, avoiding overflow
        // in the size check for a hostile length prefix.
        if (data.size() - pos < bulk_size || data.size() - pos - bulk_size < 2) {
            return DecodeResult::kIncomplete;
        }
        if (data[pos + bulk_size] != '\r' || data[pos + bulk_size + 1] != '\n') {
            return DecodeResult::kError;
        }
        args.emplace_back(data.substr(pos, bulk_size));
        pos += bulk_size + 2;
    }

    Command parsed;
    parsed.verb = verb_from(args.front());
    args.erase(args.begin());
    if (parsed.verb == Verb::kSet && args.size() >= 2) {
        for (std::size_t i = 2; i + 1 < args.size(); i += 2) {
            const bool seconds = equals_ignore_case(args[i], "EX");
            const bool milliseconds = equals_ignore_case(args[i], "PX");
            if (seconds || milliseconds) {
                const IntegerParse ttl = parse_integer(args[i + 1]);
                const std::int64_t multiplier = seconds ? 1000 : 1;
                if (ttl.ok && ttl.value > 0 &&
                    ttl.value <= std::numeric_limits<std::int64_t>::max() / multiplier) {
                    parsed.ttl_ms = ttl.value * multiplier;
                }
            }
        }
    }
    parsed.args = std::move(args);
    in.consume(pos);
    out = std::move(parsed);
    return DecodeResult::kComplete;
}

}  // namespace kvcore::protocol
