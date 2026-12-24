#include "kvcore/protocol/command.hpp"

#include <algorithm>
#include <cctype>

namespace kvcore {

namespace {

bool equals_ignore_case(std::string_view lhs, std::string_view rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        const auto left = static_cast<unsigned char>(lhs[i]);
        const auto right = static_cast<unsigned char>(rhs[i]);
        if (std::toupper(left) != std::toupper(right)) {
            return false;
        }
    }
    return true;
}

}  // namespace

Verb verb_from(std::string_view name) noexcept {
    if (equals_ignore_case(name, "PING"))
        return Verb::kPing;
    if (equals_ignore_case(name, "GET"))
        return Verb::kGet;
    if (equals_ignore_case(name, "SET"))
        return Verb::kSet;
    if (equals_ignore_case(name, "DEL"))
        return Verb::kDel;
    if (equals_ignore_case(name, "EXISTS"))
        return Verb::kExists;
    if (equals_ignore_case(name, "EXPIRE"))
        return Verb::kExpire;
    if (equals_ignore_case(name, "TTL"))
        return Verb::kTtl;
    if (equals_ignore_case(name, "INCR"))
        return Verb::kIncr;
    if (equals_ignore_case(name, "SCAN"))
        return Verb::kScan;
    if (equals_ignore_case(name, "INFO"))
        return Verb::kInfo;
    if (equals_ignore_case(name, "DBSIZE"))
        return Verb::kDbsize;
    if (equals_ignore_case(name, "ECHO"))
        return Verb::kEcho;
    return Verb::kUnknown;
}

std::string_view to_string(Verb verb) noexcept {
    switch (verb) {
        case Verb::kPing:
            return "PING";
        case Verb::kGet:
            return "GET";
        case Verb::kSet:
            return "SET";
        case Verb::kDel:
            return "DEL";
        case Verb::kExists:
            return "EXISTS";
        case Verb::kExpire:
            return "EXPIRE";
        case Verb::kTtl:
            return "TTL";
        case Verb::kIncr:
            return "INCR";
        case Verb::kScan:
            return "SCAN";
        case Verb::kInfo:
            return "INFO";
        case Verb::kDbsize:
            return "DBSIZE";
        case Verb::kEcho:
            return "ECHO";
        case Verb::kUnknown:
            return "UNKNOWN";
    }
    return "UNKNOWN";
}

}  // namespace kvcore
