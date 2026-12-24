#include <string>

#include <gtest/gtest.h>

#include "kvcore/metrics/metrics.hpp"

namespace {

TEST(Metrics, RenderContainsCountersAndMemorySections) {
    kvcore::metrics::Metrics metrics;
    metrics.commands_total.store(42);
    metrics.expired_keys.store(7);
    metrics.evicted_keys.store(3);
    metrics.fsync_count.store(9);
    metrics.fsync_max_us.store(1234);
    metrics.fsync_slow_count.store(1);
    metrics.wal_bytes.store(4096);

    const std::string info = metrics.render(1024 * 1024, 17);
    EXPECT_NE(info.find("total_commands_processed:42\r\n"), std::string::npos);
    EXPECT_NE(info.find("expired_keys:7\r\n"), std::string::npos);
    EXPECT_NE(info.find("evicted_keys:3\r\n"), std::string::npos);
    EXPECT_NE(info.find("fsync_count:9\r\n"), std::string::npos);
    EXPECT_NE(info.find("fsync_max_us:1234\r\n"), std::string::npos);
    EXPECT_NE(info.find("fsync_slow_count:1\r\n"), std::string::npos);
    EXPECT_NE(info.find("wal_bytes:4096\r\n"), std::string::npos);
    EXPECT_NE(info.find("used_memory_rss:1048576\r\n"), std::string::npos);
    EXPECT_NE(info.find("used_memory_human:1.0M\r\n"), std::string::npos);
    EXPECT_NE(info.find("db0:keys=17\r\n"), std::string::npos);
}

TEST(Metrics, DefaultsAreZeroAndEmptyRenderIsWellFormed) {
    kvcore::metrics::Metrics metrics;
    const std::string info = metrics.render(0, 0);
    EXPECT_NE(info.find("total_commands_processed:0\r\n"), std::string::npos);
    EXPECT_NE(info.find("used_memory_human:0B\r\n"), std::string::npos);
    EXPECT_NE(info.find("db0:keys=0\r\n"), std::string::npos);
}

}  // namespace
