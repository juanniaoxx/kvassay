#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "kvcore/persistence/segment.hpp"
#include "kvcore/persistence/wal.hpp"
#include "temp_dir.hpp"

namespace {

using kvcore::Command;
using kvcore::Verb;
using kvcore::persistence::SegmentManager;
using kvcore::persistence::Wal;
using kvcore::persistence::WalOptions;
using kvcore::test::TempDir;

WalOptions options_for(const TempDir& dir) {
    WalOptions options;
    options.dir = dir.path();
    options.commit_batch = 4;
    options.commit_interval_us = 1000;
    return options;
}

Command set_command(std::string key, std::string value) {
    Command command;
    command.verb = Verb::kSet;
    command.args = {std::move(key), std::move(value)};
    command.ttl_ms = 5000;
    command.expire_at_ms = 123456789;
    return command;
}

std::vector<std::string> segment_files(const TempDir& dir) {
    std::vector<std::string> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir.path())) {
        if (entry.is_regular_file()) {
            files.push_back(entry.path().string());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::vector<Command> replay(const TempDir& dir) {
    SegmentManager manager(dir.path(), 64UL * 1024 * 1024);
    std::vector<Command> commands;
    EXPECT_TRUE(manager
                    .replay_tail([&](const Command& command) {
                        commands.push_back(command);
                    })
                    .is_ok());
    return commands;
}

TEST(Wal, RoundTripsCommandsThroughSegmentReplay) {
    TempDir dir;
    Wal wal(options_for(dir));
    ASSERT_TRUE(wal.open().is_ok());

    Command ping;
    ping.verb = Verb::kPing;
    Command del;
    del.verb = Verb::kDel;
    del.args = {"key"};
    ASSERT_TRUE(wal.append(ping).is_ok());
    ASSERT_TRUE(wal.append(set_command("key", "value")).is_ok());
    ASSERT_TRUE(wal.append(del).is_ok());
    ASSERT_TRUE(wal.sync().is_ok());
    EXPECT_EQ(wal.committed_seq(), 3U);

    const auto stats = wal.stats();
    EXPECT_GE(stats.fsync_count, 1U);
    EXPECT_GT(stats.bytes_written, 0U);
    EXPECT_EQ(stats.committed_seq, 3U);
    wal.stop();

    const std::vector<Command> commands = replay(dir);
    ASSERT_EQ(commands.size(), 3U);
    EXPECT_EQ(commands[0].verb, Verb::kPing);
    EXPECT_EQ(commands[1].verb, Verb::kSet);
    EXPECT_EQ(commands[1].args, std::vector<std::string>({"key", "value"}));
    EXPECT_EQ(commands[1].ttl_ms, 5000);
    EXPECT_EQ(commands[1].expire_at_ms, 123456789);
    EXPECT_EQ(commands[2].verb, Verb::kDel);
    EXPECT_EQ(commands[2].args, std::vector<std::string>({"key"}));
}

TEST(Wal, CommittedSequenceOnlyMovesForwardAfterSync) {
    TempDir dir;
    Wal wal(options_for(dir));
    ASSERT_TRUE(wal.open().is_ok());
    ASSERT_TRUE(wal.append(set_command("a", "1")).is_ok());
    ASSERT_TRUE(wal.sync().is_ok());
    const std::uint64_t first = wal.committed_seq();
    ASSERT_TRUE(wal.append(set_command("b", "2")).is_ok());
    ASSERT_TRUE(wal.sync().is_ok());
    const std::uint64_t second = wal.committed_seq();
    EXPECT_EQ(first, 1U);
    EXPECT_EQ(second, 2U);
    EXPECT_GT(second, first);
    wal.stop();
}

TEST(Wal, TruncatedTailRecoversAllCompleteRecords) {
    TempDir dir;
    {
        Wal wal(options_for(dir));
        ASSERT_TRUE(wal.open().is_ok());
        for (int i = 0; i < 5; ++i) {
            ASSERT_TRUE(wal.append(set_command("k" + std::to_string(i), "value")).is_ok());
        }
        ASSERT_TRUE(wal.sync().is_ok());
        wal.stop();
    }

    const std::vector<std::string> files = segment_files(dir);
    ASSERT_EQ(files.size(), 1U);
    const auto original_size = std::filesystem::file_size(files.back());
    ASSERT_GT(original_size, 7U);
    std::filesystem::resize_file(files.back(), original_size - 7);

    const std::vector<Command> after_damage = replay(dir);
    ASSERT_EQ(after_damage.size(), 4U);
    EXPECT_EQ(after_damage.back().args[0], "k3");

    // A repaired tail must be appendable again without carrying the damage
    // forward into the next recovery.
    {
        Wal wal(options_for(dir));
        ASSERT_TRUE(wal.open().is_ok());
        ASSERT_TRUE(wal.append(set_command("after", "repair")).is_ok());
        ASSERT_TRUE(wal.sync().is_ok());
        wal.stop();
    }
    const std::vector<Command> after_append = replay(dir);
    ASSERT_EQ(after_append.size(), 5U);
    EXPECT_EQ(after_append.back().args[0], "after");
    EXPECT_EQ(after_append.back().args[1], "repair");
}

TEST(Wal, BadCrcStopsAtTheLastGoodRecord) {
    TempDir dir;
    {
        Wal wal(options_for(dir));
        ASSERT_TRUE(wal.open().is_ok());
        for (int i = 0; i < 3; ++i) {
            ASSERT_TRUE(wal.append(set_command("k" + std::to_string(i), "value")).is_ok());
        }
        ASSERT_TRUE(wal.sync().is_ok());
        wal.stop();
    }

    const std::vector<std::string> files = segment_files(dir);
    ASSERT_EQ(files.size(), 1U);
    {
        std::fstream file(files.back(), std::ios::in | std::ios::out | std::ios::binary);
        ASSERT_TRUE(file.good());
        file.seekp(-1, std::ios::end);
        char last = 0;
        file.read(&last, 1);
        file.clear();
        file.seekp(-1, std::ios::end);
        last = static_cast<char>(last ^ 0x5A);
        file.write(&last, 1);
        ASSERT_TRUE(file.good());
    }

    const std::vector<Command> commands = replay(dir);
    ASSERT_EQ(commands.size(), 2U);
    EXPECT_EQ(commands.back().args[0], "k1");
}

TEST(Wal, RotatesSegmentsAndReplaysThemInOrder) {
    TempDir dir;
    WalOptions options = options_for(dir);
    options.segment_bytes = 1;
    options.commit_batch = 1;
    options.commit_interval_us = 0;
    Wal wal(options);
    ASSERT_TRUE(wal.open().is_ok());
    for (int i = 0; i < 8; ++i) {
        ASSERT_TRUE(wal.append(set_command("k" + std::to_string(i), "v")).is_ok());
        ASSERT_TRUE(wal.sync().is_ok());
    }
    wal.stop();

    EXPECT_GT(segment_files(dir).size(), 1U);
    const std::vector<Command> commands = replay(dir);
    ASSERT_EQ(commands.size(), 8U);
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(commands[static_cast<std::size_t>(i)].args[0], "k" + std::to_string(i));
    }
}

TEST(SegmentManager, RollCreatesIncreasingIds) {
    TempDir dir;
    SegmentManager manager(dir.path(), 1024);
    std::int64_t first = 0;
    std::int64_t second = 0;
    ASSERT_TRUE(manager.roll(&first).is_ok());
    ASSERT_TRUE(manager.roll(&second).is_ok());
    EXPECT_EQ(first, 1);
    EXPECT_EQ(second, 2);
    EXPECT_EQ(segment_files(dir).size(), 2U);
}

}  // namespace
