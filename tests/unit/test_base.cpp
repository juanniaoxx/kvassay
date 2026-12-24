#include <string_view>

#include <gtest/gtest.h>

#include "kvcore/base/status.hpp"

namespace {

TEST(Status, OkAndErrorAreDistinct) {
    const kvcore::Status ok = kvcore::Status::ok();
    EXPECT_TRUE(ok.is_ok());
    EXPECT_FALSE(ok.is_error());
    EXPECT_TRUE(ok.message().empty());

    const kvcore::Status error{kvcore::StatusCode::kIoError, "disk full"};
    EXPECT_FALSE(error.is_ok());
    EXPECT_TRUE(error.is_error());
    EXPECT_EQ(error.code(), kvcore::StatusCode::kIoError);
    EXPECT_EQ(error.message(), "disk full");
}

TEST(Status, CodesHaveStableNames) {
    EXPECT_EQ(kvcore::to_string(kvcore::StatusCode::kOk), "ok");
    EXPECT_EQ(kvcore::to_string(kvcore::StatusCode::kNotFound), "not_found");
    EXPECT_EQ(kvcore::to_string(kvcore::StatusCode::kInvalidArgument), "invalid_argument");
    EXPECT_EQ(kvcore::to_string(kvcore::StatusCode::kOutOfMemory), "out_of_memory");
    EXPECT_EQ(kvcore::to_string(kvcore::StatusCode::kIoError), "io_error");
    EXPECT_EQ(kvcore::to_string(kvcore::StatusCode::kClosed), "closed");
    EXPECT_EQ(kvcore::to_string(kvcore::StatusCode::kProtocolError), "protocol_error");
}

}  // namespace
