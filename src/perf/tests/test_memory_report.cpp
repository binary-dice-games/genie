// MIT License © 2026 Binary Dice Games
/// @file test_memory_report.cpp
#include <gtest/gtest.h>

#include "src/perf/memory_report.hpp"

#include <chrono>

namespace perf = bdg::genie::perf;
using perf::memory_category;
using perf::memory_domain;

namespace {

const std::vector<perf::memory_item> kItems = {
    {memory_domain::gpu, memory_category::textures, "b.png", "", 100},
    {memory_domain::gpu, memory_category::textures, "a.png", "", 300},
    {memory_domain::gpu, memory_category::fonts, "atlas", "", 50},
    {memory_domain::system, memory_category::textures, "cpu", "", 7},
};

} // namespace

TEST(MemoryReport, SumsEachDomainByCategory) {
  const auto gpu = perf::summarize_memory(kItems, memory_domain::gpu);
  EXPECT_EQ(gpu.total, 450u);
  EXPECT_EQ(gpu.bytes[static_cast<size_t>(memory_category::textures)], 400u);
  EXPECT_EQ(perf::summarize_memory(kItems, memory_domain::system).total, 7u);
}

TEST(MemoryReport, ListsACategoryLargestFirst) {
  const auto items = perf::memory_items_of(kItems, memory_domain::gpu, memory_category::textures);
  ASSERT_EQ(items.size(), 2u);
  EXPECT_EQ(items[0].name, "a.png");
  EXPECT_EQ(items[1].name, "b.png");
}

TEST(MemoryReport, FormatsBytes) {
  EXPECT_EQ(perf::format_bytes(512), "512 B");
  EXPECT_EQ(perf::format_bytes(1536), "1.5 KB");
  EXPECT_EQ(perf::format_bytes(12ull << 20), "12.0 MB");
  EXPECT_EQ(perf::format_bytes(5ull << 28), "1.25 GB");
}

TEST(MemoryMonitor, PublishesOnlyWhileWantedAndAtMostTwiceASecond) {
  auto& monitor = perf::memory_monitor::instance();
  const auto now = perf::memory_monitor::clock::now();
  EXPECT_FALSE(monitor.due(now));
  monitor.acquire();
  EXPECT_TRUE(monitor.due(now));
  monitor.publish(kItems, now);
  EXPECT_FALSE(monitor.due(now + std::chrono::milliseconds{100}));
  EXPECT_TRUE(monitor.due(now + perf::memory_monitor::kPublishInterval));
  EXPECT_EQ(monitor.published().size(), kItems.size());
  monitor.release();
  EXPECT_TRUE(monitor.published().empty());
}

TEST(MemoryMonitor, RemembersWhatAHandleHolds) {
  auto& monitor = perf::memory_monitor::instance();
  int handle = 0;
  EXPECT_TRUE(monitor.label_of(&handle).second.empty());
  monitor.label(&handle, memory_category::video, "intro.ogv");
  EXPECT_EQ(monitor.label_of(&handle), std::make_pair(memory_category::video, std::string{"intro.ogv"}));
  monitor.forget(&handle);
  EXPECT_TRUE(monitor.label_of(&handle).second.empty());
}
