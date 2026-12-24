#include <algorithm>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "kvcore/storage/dict.hpp"

namespace {

std::vector<std::string> scan_all(kvcore::Dict& dict, std::size_t count = 7) {
    std::vector<std::string> keys;
    std::uint64_t cursor = 0;
    do {
        cursor = dict.scan(cursor, count, keys);
    } while (cursor != 0);
    return keys;
}

TEST(Dict, SetGetOverwriteErase) {
    kvcore::Dict dict;
    ASSERT_TRUE(dict.set("session", "one", 5000, 10).is_ok());
    ASSERT_TRUE(dict.set("session", "two", 6000, 20).is_ok());

    const auto entry = dict.get("session");
    ASSERT_TRUE(entry.has_value());
    EXPECT_EQ(entry->value, "two");
    EXPECT_EQ(entry->expire_at_ms, 6000);
    EXPECT_EQ(dict.size(), 1U);

    EXPECT_FALSE(dict.erase("missing"));
    EXPECT_TRUE(dict.erase("session"));
    EXPECT_FALSE(dict.get("session").has_value());
    EXPECT_EQ(dict.size(), 0U);
}

TEST(Dict, GetWithTimestampUpdatesAccessTime) {
    kvcore::Dict dict;
    ASSERT_TRUE(dict.set("key", "value", -1, 100).is_ok());
    const auto before = dict.get("key");
    ASSERT_TRUE(before.has_value());
    EXPECT_EQ(before->last_access_ms, 100);

    const auto touched = dict.get("key", 900);
    ASSERT_TRUE(touched.has_value());
    EXPECT_EQ(touched->last_access_ms, 900);
    EXPECT_EQ(dict.get("key")->last_access_ms, 900);
}

TEST(Dict, ScanCoversEveryKeyAcrossAnInProgressRehash) {
    kvcore::Dict dict;
    std::set<std::string> expected;
    for (int i = 0; i < 128; ++i) {
        const std::string key = "k" + std::to_string(i);
        expected.insert(key);
        ASSERT_TRUE(dict.set(key, "v", -1).is_ok());
    }
    // The 129th insert grows 128 -> 256 buckets. Only eight old buckets are
    // migrated per write, so the scan below runs while rehash is in progress.
    ASSERT_TRUE(dict.set("k128", "v", -1).is_ok());
    expected.insert("k128");

    const std::vector<std::string> found = scan_all(dict);
    const std::set<std::string> actual(found.begin(), found.end());
    EXPECT_EQ(actual, expected);
    EXPECT_EQ(found.size(), expected.size());
}

TEST(Dict, GetEraseAndSampleRemainCorrectDuringRehash) {
    kvcore::Dict dict;
    for (int i = 0; i < 128; ++i) {
        ASSERT_TRUE(dict.set("key:" + std::to_string(i), "value", -1).is_ok());
    }
    ASSERT_TRUE(dict.set("key:128", "value", -1).is_ok());

    EXPECT_TRUE(dict.erase("key:0"));
    EXPECT_FALSE(dict.get("key:0").has_value());
    EXPECT_TRUE(dict.get("key:127").has_value());
    EXPECT_TRUE(dict.get("key:128").has_value());
    EXPECT_EQ(dict.size(), 128U);

    const std::vector<std::string> sample = dict.sample_keys(20);
    EXPECT_EQ(sample.size(), 20U);
    const std::set<std::string> unique(sample.begin(), sample.end());
    EXPECT_EQ(unique.size(), sample.size());
    for (const std::string& key : sample) {
        EXPECT_TRUE(dict.get(key).has_value()) << key;
    }
}

TEST(Dict, MatchesMapModelUnderMixedOperations) {
    kvcore::Dict dict;
    std::map<std::string, std::string> model;
    std::mt19937 rng(42);
    for (int step = 0; step < 5000; ++step) {
        const std::string key = "k" + std::to_string(rng() % 300);
        switch (rng() % 4) {
            case 0:
            case 1: {
                const std::string value = "v" + std::to_string(rng());
                ASSERT_TRUE(dict.set(key, value, -1).is_ok());
                model[key] = value;
                break;
            }
            case 2:
                EXPECT_EQ(dict.erase(key), model.erase(key) != 0);
                break;
            default: {
                const auto entry = dict.get(key);
                const auto it = model.find(key);
                ASSERT_EQ(entry.has_value(), it != model.end());
                if (entry.has_value()) {
                    EXPECT_EQ(entry->value, it->second);
                }
            }
        }
    }

    EXPECT_EQ(dict.size(), model.size());
    const std::vector<std::string> found = scan_all(dict, 3);
    std::set<std::string> actual(found.begin(), found.end());
    std::set<std::string> expected;
    for (const auto& [key, value] : model) {
        expected.insert(key);
    }
    EXPECT_EQ(actual, expected);
    EXPECT_EQ(found.size(), actual.size());
}

TEST(Dict, MemoryEstimateTracksInsertsAndErasures) {
    kvcore::Dict dict;
    ASSERT_TRUE(dict.set("a", "1234567890", -1).is_ok());
    const std::size_t after_first = dict.estimated_memory_bytes();
    EXPECT_GT(after_first, 0U);
    ASSERT_TRUE(dict.set("b", std::string(1000, 'x'), -1).is_ok());
    EXPECT_GT(dict.estimated_memory_bytes(), after_first);
    EXPECT_TRUE(dict.erase("b"));
    EXPECT_LT(dict.estimated_memory_bytes(), after_first + 1000);
    EXPECT_TRUE(dict.erase("a"));
    EXPECT_GT(dict.estimated_memory_bytes(), 0U);  // bucket array remains allocated
}

TEST(Dict, ScanReturnsZeroForEmptyTable) {
    kvcore::Dict dict;
    std::vector<std::string> out;
    EXPECT_EQ(dict.scan(0, 10, out), 0U);
    EXPECT_TRUE(out.empty());
}

}  // namespace
