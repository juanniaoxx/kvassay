#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "fake_clock.hpp"
#include "kvcore/storage/dict.hpp"
#include "kvcore/storage/evict.hpp"
#include "kvcore/storage/expire.hpp"

namespace {

using kvcore::Dict;
using kvcore::Entry;
using kvcore::Expirer;
using kvcore::LruEvictor;
using kvcore::test::FakeClock;

TEST(Expirer, LazyPathUsesAnExactMillisecondBoundary) {
    FakeClock clock;
    clock.set(1000);
    Dict dict;
    Expirer expirer(dict, clock);
    ASSERT_TRUE(dict.set("session", "value", 2000).is_ok());
    const Entry entry = *dict.get("session");

    clock.set(1999);
    EXPECT_FALSE(expirer.remove_if_expired("session", entry));
    EXPECT_TRUE(dict.get("session").has_value());

    clock.set(2000);
    EXPECT_TRUE(expirer.remove_if_expired("session", entry));
    EXPECT_FALSE(dict.get("session").has_value());
}

TEST(Expirer, NeverExpiresKeysAreUntouched) {
    FakeClock clock;
    clock.set(100000);
    Dict dict;
    Expirer expirer(dict, clock);
    ASSERT_TRUE(dict.set("permanent", "value", -1).is_ok());
    const Entry entry = *dict.get("permanent");
    EXPECT_FALSE(expirer.remove_if_expired("permanent", entry));
    EXPECT_TRUE(dict.get("permanent").has_value());
}

TEST(Expirer, ActiveCycleDrainsExpiredKeysInBoundedRounds) {
    FakeClock clock;
    clock.set(1000);
    Dict dict;
    Expirer expirer(dict, clock);
    for (int i = 0; i < 1000; ++i) {
        ASSERT_TRUE(dict.set("k" + std::to_string(i), "v", 1500).is_ok());
    }
    clock.set(1500);

    std::size_t total = 0;
    for (int cycle = 0; cycle < 20 && dict.size() > 0; ++cycle) {
        const std::size_t deleted = expirer.active_expire_cycle();
        EXPECT_LE(deleted, Expirer::kSampleSize * Expirer::kMaxRounds);
        total += deleted;
    }
    EXPECT_EQ(total, 1000U);
    EXPECT_EQ(dict.size(), 0U);
}

TEST(Expirer, ActiveCycleStopsWhenFewSampledKeysAreExpired) {
    FakeClock clock;
    clock.set(1000);
    Dict dict;
    Expirer expirer(dict, clock);
    for (int i = 0; i < 99; ++i) {
        ASSERT_TRUE(dict.set("live" + std::to_string(i), "v", -1).is_ok());
    }
    ASSERT_TRUE(dict.set("expired", "v", 1001).is_ok());
    clock.set(2000);

    const std::size_t deleted = expirer.active_expire_cycle();
    // With 20 samples the expected live/expired mix stops after one round, so
    // the CPU budget is not spent spinning on the whole keyspace.
    EXPECT_LE(deleted, 20U);
    EXPECT_EQ(dict.size(), 100U - deleted);
}

TEST(Expirer, ActiveCycleDoesNothingForLiveKeys) {
    FakeClock clock;
    Dict dict;
    Expirer expirer(dict, clock);
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(dict.set("k" + std::to_string(i), "v", 5000).is_ok());
    }
    clock.set(1000);
    EXPECT_EQ(expirer.active_expire_cycle(), 0U);
    EXPECT_EQ(dict.size(), 100U);
}

TEST(LruEvictor, ZeroLimitMeansUnlimited) {
    FakeClock clock;
    Dict dict;
    LruEvictor evictor(dict, clock, 0);
    ASSERT_TRUE(dict.set("key", "value", -1).is_ok());
    EXPECT_EQ(evictor.evict_if_needed(), 0U);
    EXPECT_TRUE(dict.get("key").has_value());
}

TEST(LruEvictor, EvictsOldestSampleUntilBelowWatermark) {
    FakeClock clock;
    Dict dict;
    for (int i = 0; i < 5; ++i) {
        clock.set(100 + i);
        ASSERT_TRUE(dict.set("k" + std::to_string(i), "same-size", -1, clock.now_ms()).is_ok());
    }

    Dict four_keys;
    for (int i = 1; i < 5; ++i) {
        ASSERT_TRUE(four_keys.set("k" + std::to_string(i), "same-size", -1).is_ok());
    }
    const std::size_t target = four_keys.estimated_memory_bytes();
    LruEvictor evictor(dict, clock, target);
    const std::size_t evicted = evictor.evict_if_needed();
    EXPECT_GT(evicted, 0U);
    EXPECT_FALSE(dict.get("k0").has_value());
    EXPECT_LE(dict.estimated_memory_bytes(), target);
    EXPECT_LT(dict.size(), 5U);
}

TEST(LruEvictor, DoesNotEvictAtTheBoundary) {
    FakeClock clock;
    Dict dict;
    ASSERT_TRUE(dict.set("key", "value", -1).is_ok());
    LruEvictor evictor(dict, clock, dict.estimated_memory_bytes());
    EXPECT_EQ(evictor.evict_if_needed(), 0U);
    EXPECT_TRUE(dict.get("key").has_value());
}

}  // namespace
