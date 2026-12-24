#pragma once

#include <cstdint>

#include "kvcore/base/clock.hpp"

namespace kvcore::test {

class FakeClock final : public Clock {
public:
    [[nodiscard]] std::int64_t now_ms() const override {
        return now_ms_;
    }

    void set(std::int64_t now_ms) {
        now_ms_ = now_ms;
    }

    void advance(std::int64_t delta_ms) {
        now_ms_ += delta_ms;
    }

private:
    std::int64_t now_ms_ = 0;
};

}  // namespace kvcore::test
