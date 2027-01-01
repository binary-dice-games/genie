// MIT License © 2026 Binary Dice Games
/// @file test_emitter_cycle.cpp
/// @brief When an emitter bursts, emits and ends
///        (spec/73_particle_shapes/DESIGN.md section 6).
#include <gtest/gtest.h>

#include "src/particle/emitter_cycle.hpp"

using bdg::genie::emitter_cycle;

namespace {

/// @brief What @p steps steps of @p dt add up to.
struct total {
  int bursts = 0;
  float emitted = 0.0f;
  int ends = 0;
};

total run(emitter_cycle& cycle, int steps, float dt, float duration, bool loop) {
  total t;
  for (int i = 0; i < steps; ++i) {
    const auto s = cycle.advance(dt, duration, loop);
    t.bursts += s.bursts;
    t.emitted += s.emit_seconds;
    t.ends += s.ended ? 1 : 0;
  }
  return t;
}

} // namespace

TEST(EmitterCycle, NothingHappensBeforeItStarts) {
  emitter_cycle cycle;
  const total t = run(cycle, 10, 0.1f, 1.0f, true);
  EXPECT_EQ(t.bursts, 0);
  EXPECT_EQ(t.emitted, 0.0f);
}

TEST(EmitterCycle, ALoopWithoutDurationBurstsOnceAndEmitsForEver) {
  emitter_cycle cycle;
  cycle.start();
  const total t = run(cycle, 100, 0.1f, 0.0f, true);
  EXPECT_EQ(t.bursts, 1);
  EXPECT_NEAR(t.emitted, 10.0f, 1e-3f);
  EXPECT_EQ(t.ends, 0);
}

TEST(EmitterCycle, ALoopBurstsEveryDuration) {
  emitter_cycle cycle;
  cycle.start();
  // 0.3 is no multiple of the duration; none of it is lost.
  const total t = run(cycle, 35, 0.3f, 1.0f, true); // 10.5 s
  EXPECT_EQ(t.bursts, 11);
  EXPECT_NEAR(t.emitted, 10.5f, 1e-3f);
  // Several cycles in one step.
  EXPECT_EQ(cycle.advance(3.0f, 1.0f, true).bursts, 3);
}

TEST(EmitterCycle, AOneShotWithoutDurationOnlyBursts) {
  emitter_cycle cycle;
  cycle.start();
  const auto s = cycle.advance(0.1f, 0.0f, false);
  EXPECT_EQ(s.bursts, 1);
  EXPECT_EQ(s.emit_seconds, 0.0f);
  EXPECT_TRUE(s.ended);
  EXPECT_FALSE(cycle.running());
  EXPECT_EQ(run(cycle, 5, 0.1f, 0.0f, false).bursts, 0);
}

TEST(EmitterCycle, AOneShotEmitsForExactlyItsDuration) {
  emitter_cycle cycle;
  cycle.start();
  const total t = run(cycle, 20, 0.3f, 1.0f, false);
  EXPECT_EQ(t.bursts, 1);
  EXPECT_NEAR(t.emitted, 1.0f, 1e-5f);
  EXPECT_EQ(t.ends, 1);
}

TEST(EmitterCycle, StartingAgainBeginsAnew) {
  emitter_cycle cycle;
  cycle.start();
  run(cycle, 2, 0.3f, 1.0f, false);
  cycle.start();
  const total t = run(cycle, 20, 0.3f, 1.0f, false);
  EXPECT_EQ(t.bursts, 1);
  EXPECT_NEAR(t.emitted, 1.0f, 1e-5f);
  cycle.start();
  cycle.stop();
  EXPECT_EQ(run(cycle, 3, 0.1f, 0.0f, true).bursts, 0);
}

TEST(EmitterCycle, SettingsMayChangeDuringACycle) {
  emitter_cycle cycle;
  cycle.start();
  cycle.advance(0.9f, 2.0f, true);
  // Shorter than what has passed: the next cycle, now.
  EXPECT_EQ(cycle.advance(0.0f, 0.5f, true).bursts, 1);
  EXPECT_TRUE(cycle.advance(0.1f, 0.3f, false).ended);
}

TEST(EmitterCycle, ATinyDurationDoesNotStall) {
  emitter_cycle cycle;
  cycle.start();
  EXPECT_LE(cycle.advance(0.25f, 1e-7f, true).bursts, 101);
}
