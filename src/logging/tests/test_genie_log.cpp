// MIT License © 2026 Binary Dice Games

#include <gtest/gtest.h>

#include "src/logging/genie_log.hpp"

#include <algorithm>
#include <thread>
#include <vector>

namespace genie = bdg::genie;

namespace {

class GenieLogTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::log_clear(); }
};

} // namespace

TEST_F(GenieLogTest, RecordsLevelComponentAndMessageInOrder) {
  genie::log_info("physics", "world created");
  genie::log_debug("rendering", "frame");
  auto entries = genie::log_snapshot({});
  ASSERT_EQ(entries.size(), 2u);
  EXPECT_EQ(entries[0].component, "physics");
  EXPECT_EQ(entries[0].level, genie::log_level::info);
  EXPECT_EQ(entries[0].message, "world created");
  EXPECT_EQ(entries[1].component, "rendering");
  EXPECT_LT(entries[0].seq, entries[1].seq);
}

TEST_F(GenieLogTest, FiltersByMinimumLevelComponentAndText) {
  genie::log_debug("physics", "step");
  genie::log_warning("physics", "Body fell Through floor");
  genie::log_error("assets", "decode failed");
  genie::log_filter f;
  f.min_level = genie::log_level::warning;
  EXPECT_EQ(genie::log_snapshot(f).size(), 2u);
  f.component = "assets";
  ASSERT_EQ(genie::log_snapshot(f).size(), 1u);
  EXPECT_EQ(genie::log_snapshot(f)[0].message, "decode failed");
  f = {};
  f.text = "THROUGH";
  ASSERT_EQ(genie::log_snapshot(f).size(), 1u);
  EXPECT_EQ(genie::log_snapshot(f)[0].level, genie::log_level::warning);
}

TEST_F(GenieLogTest, SnapshotLimitKeepsTheNewestEntries) {
  for (int i = 0; i < 10; ++i)
    genie::log_info("scene", std::to_string(i));
  auto entries = genie::log_snapshot({}, 3);
  ASSERT_EQ(entries.size(), 3u);
  EXPECT_EQ(entries.front().message, "7");
  EXPECT_EQ(entries.back().message, "9");
}

TEST_F(GenieLogTest, CapacityDropsTheOldestEntries) {
  for (std::size_t i = 0; i < genie::kLogCapacity + 10; ++i)
    genie::log_info("scene", std::to_string(i));
  auto entries = genie::log_snapshot({}, genie::kLogCapacity + 100);
  ASSERT_EQ(entries.size(), genie::kLogCapacity);
  EXPECT_EQ(entries.front().message, "10");
}

TEST_F(GenieLogTest, SequenceAdvancesOnWriteAndClear) {
  auto s0 = genie::log_sequence();
  genie::log_info("editor", "a");
  auto s1 = genie::log_sequence();
  EXPECT_GT(s1, s0);
  genie::log_clear();
  EXPECT_GT(genie::log_sequence(), s1);
  EXPECT_TRUE(genie::log_snapshot({}).empty());
}

TEST_F(GenieLogTest, ComponentsListsDistinctSortedTags) {
  genie::log_info("scene", "a");
  genie::log_info("audio", "b");
  genie::log_info("scene", "c");
  auto components = genie::log_components();
  ASSERT_GE(components.size(), 2u);
  EXPECT_NE(std::find(components.begin(), components.end(), "audio"),
            components.end());
  EXPECT_TRUE(std::is_sorted(components.begin(), components.end()));
}

TEST_F(GenieLogTest, ConcurrentWritersLoseNothing) {
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t)
    threads.emplace_back([] {
      for (int i = 0; i < 100; ++i)
        genie::log_info("physics", "x");
    });
  for (auto& t : threads)
    t.join();
  EXPECT_EQ(genie::log_snapshot({}).size(), 400u);
}

TEST(GenieLogLevelTest, ParseLogLevelAcceptsTheFourNamesOnly) {
  EXPECT_EQ(genie::parse_log_level("debug"), genie::log_level::debug);
  EXPECT_EQ(genie::parse_log_level("info"), genie::log_level::info);
  EXPECT_EQ(genie::parse_log_level("warning"), genie::log_level::warning);
  EXPECT_EQ(genie::parse_log_level("error"), genie::log_level::error);
  EXPECT_FALSE(genie::parse_log_level("verbose").has_value());
  EXPECT_FALSE(genie::parse_log_level("").has_value());
}

TEST(GenieLogLevelTest, EchoLevelChangesStderrOutputButNotRecording) {
  genie::set_log_echo_level(genie::log_level::error);
  testing::internal::CaptureStderr();
  genie::log_warning("test", "quiet warning");
  genie::log_error("test", "loud error");
  std::string err = testing::internal::GetCapturedStderr();
  genie::set_log_echo_level(genie::log_level::warning);
  EXPECT_EQ(err.find("quiet warning"), std::string::npos);
  EXPECT_NE(err.find("loud error"), std::string::npos);
  auto entries = genie::log_snapshot(genie::log_filter{genie::log_level::warning, "test", "quiet"});
  EXPECT_EQ(entries.size(), 1u);
}
