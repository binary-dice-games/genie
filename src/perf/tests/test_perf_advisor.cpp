// MIT License © 2026 Binary Dice Games
/**
 * @file test_perf_advisor.cpp
 * @brief Each advice rule fires above its threshold and not at it
 *        (spec/38_performance_panel PLAN step 4).
 */
#include "src/perf/perf_advisor.hpp"

#include <gtest/gtest.h>

#include <functional>

namespace {

using namespace bdg::genie::perf;

summary healthy() {
  summary s;
  s.frames = 600;
  s.budget_ms = 10.0;
  s.work.p50 = s.work.p90 = s.work.p99 = 3.0;
  return s;
}

bool mentions(const summary& s, const std::string& text, bool vsync = false) {
  for (const advice& a : advise(s, {}, vsync)) {
    if (a.message.find(text) != std::string::npos)
      return true;
  }
  return false;
}

void set_counter(summary& s, counter_id id, double v) {
  s.counters[static_cast<size_t>(id)] = v;
  s.counters_avg[static_cast<size_t>(id)] = v;
}

/// @p apply(s, over): sets the rule's input above or exactly at its threshold.
void expect_rule(const std::string& text, const std::function<void(summary&, bool)>& apply) {
  summary above = healthy();
  apply(above, true);
  summary at = healthy();
  apply(at, false);
  EXPECT_TRUE(mentions(above, text)) << text;
  EXPECT_FALSE(mentions(at, text)) << text;
}

TEST(PerfAdvisorTest, HealthySummaryGivesNoAdvice) {
  EXPECT_TRUE(advise(healthy()).empty());
}

TEST(PerfAdvisorTest, TooFewFramesGiveNoAdvice) {
  summary s = healthy();
  s.frames = 5;
  s.work.p90 = 100.0;
  EXPECT_TRUE(advise(s).empty());
}

TEST(PerfAdvisorTest, OverBudgetNamesTheLargestGroupFirst) {
  summary s = healthy();
  s.work.p50 = s.work.p90 = s.work.p99 = 11.0;
  s.groups[static_cast<size_t>(group_id::logic)].p90 = 8.0;
  const auto list = advise(s);
  ASSERT_FALSE(list.empty());
  EXPECT_EQ(list[0].level, severity::critical);
  EXPECT_NE(list[0].message.find("Logic"), std::string::npos);
}

TEST(PerfAdvisorTest, TheEditorsOwnCostIsNotBlamedOnTheGame) {
  summary s = healthy();
  s.work.p50 = s.work.p90 = s.work.p99 = 21.0;
  s.game_work.p90 = 4.0;
  s.groups[static_cast<size_t>(group_id::ui_editor)].p90 = 17.0;
  s.groups[static_cast<size_t>(group_id::logic)].p90 = 3.0;
  const auto list = advise(s, {}, false, true);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].level, severity::info);
  EXPECT_NE(list[0].message.find("editor's own interface"), std::string::npos);
  EXPECT_NE(list[0].message.find("Logic"), std::string::npos);
  EXPECT_NE(list[0].evidence.find("4.0 ms without the editor"), std::string::npos);

  // The game alone over budget is still critical, and names a game cost.
  s.game_work.p90 = 12.0;
  const auto both = advise(s, {}, false, true);
  ASSERT_EQ(both.size(), 2u);
  EXPECT_EQ(both[0].level, severity::critical);
  EXPECT_NE(both[0].message.find("Logic"), std::string::npos);

  // In a player there is no editor: the interface is the game's.
  EXPECT_NE(advise(s)[0].message.find("UI and editor"), std::string::npos);
}

TEST(PerfAdvisorTest, GameWorkIsTheFrameWithoutTheEditorGroup) {
  snapshot snap;
  for (int i = 0; i < 100; ++i) {
    frame_sample f;
    f.work_ms = 10.0f;
    f.systems[static_cast<size_t>(system_id::ui_widgets)] = 6.0f;
    f.systems[static_cast<size_t>(system_id::overlays)] = 1.0f;
    snap.frames.push_back(f);
  }
  EXPECT_FLOAT_EQ(static_cast<float>(summarize(snap, 10.0).game_work.p90), 3.0f);
}

TEST(PerfAdvisorTest, EachRuleHasAThreshold) {
  expect_rule("hitches", [](summary& s, bool over) { s.work.p99 = over ? 7.5 : 7.0; });
  expect_rule("different textures", [](summary& s, bool over) {
    set_counter(s, counter_id::draw_calls, over ? 201 : 200);
    set_counter(s, counter_id::breaks_texture, 100);
  });
  expect_rule("different shaders or shader settings", [](summary& s, bool over) {
    set_counter(s, counter_id::draw_calls, over ? 201 : 200);
    set_counter(s, counter_id::breaks_params, 100);
  });
  expect_rule("cover each other",
      [](summary& s, bool over) { set_counter(s, counter_id::overdraw, over ? 4.1 : 4.0); });
  expect_rule("Particles", [](summary& s, bool over) {
    set_counter(s, counter_id::particles_live, over ? 5001 : 5000);
    s.groups[static_cast<size_t>(group_id::particles)].p90 = 2.5;
  });
  expect_rule("cast shadows", [](summary& s, bool over) {
    s.systems[static_cast<size_t>(system_id::shadows)].p90 = over ? 2.1 : 2.0;
  });
  expect_rule("Post-processing", [](summary& s, bool over) {
    s.systems[static_cast<size_t>(system_id::post)].p90 = over ? 2.1 : 2.0;
  });
  expect_rule("Physics is", [](summary& s, bool over) {
    s.groups[static_cast<size_t>(group_id::physics)].p90 = over ? 2.1 : 2.0;
  });
  expect_rule("Script enemy.py", [](summary& s, bool over) {
    s.attributions.push_back({attribution_kind::script, "enemy.py", over ? 2.1 : 2.0, 3.0});
  });
  expect_rule("GPU is probably", [](summary& s, bool over) {
    s.present.p50 = over ? 5.1 : 5.0;
    s.present.p90 = 8.0;
  });
  expect_rule("much memory", [](summary& s, bool over) {
    set_counter(s, counter_id::texture_bytes, (over ? 513.0 : 512.0) * 1024 * 1024);
  });
}

TEST(PerfAdvisorTest, VsyncIsMentionedWhenOn) {
  summary s = healthy();
  s.present.p50 = s.present.p90 = 9.0;
  EXPECT_TRUE(mentions(s, "Vsync is on", true));
  EXPECT_FALSE(mentions(s, "Vsync is on", false));
}

TEST(PerfAdvisorTest, OneSpikeDoesNotFireAPercentileRule) {
  snapshot snap;
  for (int i = 0; i < 600; ++i) {
    frame_sample f;
    f.work_ms = i == 300 ? 80.0f : 3.0f;
    f.systems[static_cast<size_t>(system_id::physics)] = i == 300 ? 70.0f : 0.1f;
    snap.frames.push_back(f);
  }
  EXPECT_TRUE(advise(summarize(snap, 10.0)).empty());
}

} // namespace
