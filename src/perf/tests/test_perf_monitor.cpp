// MIT License © 2026 Binary Dice Games
/**
 * @file test_perf_monitor.cpp
 * @brief The performance collector and window statistics
 *        (spec/38_performance_panel PLAN step 1).
 */
#include "src/perf/perf_stats.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <thread>

namespace {

using namespace bdg::genie::perf;

uint64_t g_now = 0;
uint64_t fake_clock() {
  return g_now;
}
void advance(double ms) {
  g_now += static_cast<uint64_t>(ms * 1.0e6);
}

class PerfMonitorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    g_now = 1000;
    m.acquire();
  }
  float system_ms(const frame_sample& f, system_id id) { return f.systems[static_cast<size_t>(id)]; }
  monitor m{&fake_clock};
};

// ── Frames and scopes ────────────────────────────────────────────────────────

TEST_F(PerfMonitorTest, NestedScopesCountSelfTimeAndRowsAddUpToWork) {
  m.begin_frame();
  m.push_scope(system_id::physics);
  advance(2);
  m.push_scope(system_id::scripts);
  advance(3);
  m.pop_scope();
  advance(1);
  m.pop_scope();
  advance(4); // unclaimed
  m.push_scope(system_id::ui_submit);
  m.begin_present();
  advance(5);
  m.end_present();
  m.pop_scope();
  m.end_frame();

  const auto snap = m.take_snapshot(10);
  ASSERT_EQ(snap.frames.size(), 1u);
  const frame_sample& f = snap.frames[0];
  EXPECT_FLOAT_EQ(system_ms(f, system_id::physics), 3.0f);
  EXPECT_FLOAT_EQ(system_ms(f, system_id::scripts), 3.0f);
  EXPECT_FLOAT_EQ(system_ms(f, system_id::other), 4.0f);
  EXPECT_FLOAT_EQ(f.work_ms, 10.0f);
  EXPECT_FLOAT_EQ(f.present_ms, 5.0f);
  EXPECT_FLOAT_EQ(system_ms(f, system_id::ui_submit), 0.0f); // waiting is not work
  float total = 0;
  for (float v : f.systems)
    total += v;
  EXPECT_FLOAT_EQ(total, f.work_ms);
}

TEST_F(PerfMonitorTest, IdleGapIsExcludedOnlyWhenNotRunning) {
  auto frame = [&](double gap, bool running) {
    advance(gap);
    m.begin_frame();
    m.set_running(running);
    advance(1);
    m.end_frame();
  };
  frame(0, false);
  frame(500, false);
  frame(500, true);
  const auto snap = m.take_snapshot(10);
  ASSERT_EQ(snap.frames.size(), 3u);
  EXPECT_FALSE(snap.frames[0].interval_valid); // first frame
  EXPECT_FALSE(snap.frames[1].interval_valid);
  EXPECT_TRUE(snap.frames[2].interval_valid);
  EXPECT_FLOAT_EQ(snap.frames[2].interval_ms, 501.0f);
}

TEST_F(PerfMonitorTest, RingKeepsTheNewestFrames) {
  for (size_t i = 0; i < kHistoryCapacity + 5; ++i) {
    m.begin_frame();
    m.add(counter_id::draw_calls, static_cast<double>(i));
    m.end_frame();
  }
  const auto snap = m.take_snapshot(2);
  ASSERT_EQ(snap.frames.size(), 2u);
  EXPECT_EQ(snap.frames[1].counters[static_cast<size_t>(counter_id::draw_calls)],
      static_cast<double>(kHistoryCapacity + 4));
  EXPECT_EQ(m.take_snapshot(100000).frames.size(), kHistoryCapacity);
}

TEST_F(PerfMonitorTest, OtherThreadsOnlyAddBackgroundTime) {
  m.begin_frame();
  std::thread([&] {
    m.push_scope(system_id::physics);
    m.add(counter_id::draw_calls, 3);
    m.add_background(background_id::asset_decode, 2'000'000);
    m.pop_scope();
  }).join();
  advance(1);
  m.end_frame();
  const frame_sample f = m.take_snapshot(1).frames.at(0);
  EXPECT_EQ(system_ms(f, system_id::physics), 0.0f);
  EXPECT_EQ(f.counters[static_cast<size_t>(counter_id::draw_calls)], 0.0);
  EXPECT_FLOAT_EQ(f.background[static_cast<size_t>(background_id::asset_decode)], 2.0f);
}

TEST_F(PerfMonitorTest, DisabledCollectionRecordsNothing) {
  m.release();
  EXPECT_FALSE(m.enabled());
  m.begin_frame();
  m.push_scope(system_id::physics);
  m.pop_scope();
  m.end_frame();
  EXPECT_TRUE(m.take_snapshot(10).frames.empty());
  EXPECT_EQ(m.last_sequence(), 0u);
}

TEST_F(PerfMonitorTest, ViewsRecordTheirOwnShare) {
  m.begin_frame();
  for (uint64_t view : {7u, 8u}) {
    m.begin_view(view);
    m.push_scope(system_id::lighting);
    advance(view == 7 ? 1 : 2);
    m.pop_scope();
    m.add(counter_id::draw_calls, view == 7 ? 10 : 20);
    m.end_view();
  }
  m.end_frame();
  const auto snap = m.take_snapshot(1);
  const summary all = summarize(snap, 16.7);
  EXPECT_DOUBLE_EQ(all.system(system_id::lighting).last, 3.0);
  EXPECT_DOUBLE_EQ(all.counter(counter_id::draw_calls), 30.0);
  const summary one = summarize(snap, 16.7, 8);
  EXPECT_DOUBLE_EQ(one.system(system_id::lighting).last, 2.0);
  EXPECT_DOUBLE_EQ(one.counter(counter_id::draw_calls), 20.0);
}

TEST_F(PerfMonitorTest, AttributionAveragesOverTheWindow) {
  m.begin_frame();
  m.attribute(attribution_kind::script, "enemy.py", 4.0f);
  m.attribute(attribution_kind::script, "enemy.py", 2.0f);
  m.end_frame();
  m.begin_frame();
  m.end_frame();
  const summary s = summarize(m.take_snapshot(10), 16.7);
  ASSERT_EQ(s.attributions.size(), 1u);
  EXPECT_EQ(s.attributions[0].name, "enemy.py");
  EXPECT_DOUBLE_EQ(s.attributions[0].avg_ms, 3.0);
  EXPECT_DOUBLE_EQ(s.attributions[0].max_ms, 6.0);
}

TEST(PerfScopeTest, TheEnginesShareOfScriptsIsAnEntryOfItsOwn) {
  monitor& m = monitor::instance();
  m.acquire();
  m.begin_frame();
  const auto spend = [&] {
    for (const uint64_t start = m.now_ns(); m.now_ns() - start < 1'000'000;) {
    }
  };
  {
    scope all(system_id::scripts);
    spend();
    attributed_scope one(system_id::scripts, attribution_kind::script, "enemy.py");
    spend();
  }
  {
    scope other(system_id::physics);
    spend();
  }
  m.end_frame();
  const summary s = summarize(m.take_snapshot(1), 16.7);
  m.release();
  ASSERT_EQ(s.attributions.size(), 2u);
  double credited = 0.0;
  for (const attribution_summary& a : s.attributions) {
    EXPECT_GE(a.avg_ms, 0.9);
    EXPECT_EQ(a.name, a.kind == attribution_kind::engine ? "Running scripts" : "enemy.py");
    credited += a.avg_ms;
  }
  EXPECT_NEAR(credited, s.system(system_id::scripts).last, 0.01);
}

// ── Statistics ───────────────────────────────────────────────────────────────

TEST(PerfStatsTest, NearestRankPercentiles) {
  EXPECT_EQ(percentile({}, 50), 0.0);
  EXPECT_EQ(percentile({4.0f}, 10), 4.0);
  EXPECT_EQ(percentile({4.0f}, 99), 4.0);
  const std::vector<float> v{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  EXPECT_EQ(percentile(v, 10), 1.0);
  EXPECT_EQ(percentile(v, 25), 3.0);
  EXPECT_EQ(percentile(v, 50), 5.0);
  EXPECT_EQ(percentile(v, 90), 9.0);
  EXPECT_EQ(percentile(v, 99), 10.0);
  EXPECT_EQ(compute_series({}).max, 0.0);
}

TEST(PerfStatsTest, FpsAndBudget) {
  snapshot snap;
  for (int i = 0; i < 4; ++i) {
    frame_sample f;
    f.interval_ms = 20.0f;
    f.interval_valid = true;
    f.work_ms = i == 0 ? 30.0f : 5.0f;
    snap.frames.push_back(f);
  }
  const summary s = summarize(snap, 16.7);
  EXPECT_DOUBLE_EQ(s.fps, 50.0);
  EXPECT_DOUBLE_EQ(s.fps_1pct_low, 50.0);
  EXPECT_DOUBLE_EQ(s.over_budget, 0.25);
}

} // namespace

// Each counter has its own stable name (trace and stats keys).
TEST(PerfIdsTest, CounterNamesAreDistinct) {
  std::set<std::string> names;
  for (size_t i = 0; i < kCounterCount; ++i) {
    const char* name = counter_name(static_cast<counter_id>(i));
    ASSERT_NE(name, nullptr);
    EXPECT_TRUE(names.insert(name).second) << name;
  }
  EXPECT_STREQ(counter_name(counter_id::nav_tasks_pending), "nav_tasks_pending");
  EXPECT_STREQ(counter_name(counter_id::gpu_ms), "gpu_ms");
}
