#include "kvcore/base/status.hpp"

namespace kvcore {

std::string_view to_string(StatusCode code) noexcept {
    switch (code) {
        case StatusCode::kOk:
            return "ok";
        case StatusCode::kNotFound:
            return "not_found";
        case StatusCode::kInvalidArgument:
            return "invalid_argument";
        case StatusCode::kOutOfMemory:
            return "out_of_memory";
        case StatusCode::kIoError:
            return "io_error";
        case StatusCode::kClosed:
            return "closed";
        case StatusCode::kProtocolError:
            return "protocol_error";
    }
    return "unknown";
}

}  // namespace kvcore
