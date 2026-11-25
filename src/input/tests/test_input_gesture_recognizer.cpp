// MIT License © 2026 Binary Dice Games
// Tests for genie::gesture_recognizer (spec/12_input/DESIGN.md's
// "`input_gesture_recognizer.hpp/.cpp`" section) -- pure logic, driven entirely
// with synthetic touch_point lists and explicit timestamps (never the real
// steady_clock), so these tests are deterministic and headless-safe, mirroring
// test_input_manager.cpp's own "never touch real SDL" precedent for the same
// reason.
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES // M_PI on MSVC
#endif

#include <gtest/gtest.h>

#include "src/input/input_gesture_recognizer.hpp"

#include <chrono>
#include <cmath>

using namespace bdg::genie;
using namespace std::chrono_literals;
namespace bison = bdg::bison;

namespace {

// A fixed, arbitrary origin -- only relative offsets from this matter.
const std::chrono::steady_clock::time_point kT0 = std::chrono::steady_clock::time_point{};

} // namespace

// ── tap ──────────────────────────────────────────────────────────────────

TEST(GestureRecognizerTest, TapFiresOnQuickShortTouch) {
  gesture_recognizer g;
  g.update({{1, 0.5f, 0.5f}}, kT0);
  g.update({}, kT0 + 100ms); // lifted quickly, no movement

  const gesture_result& r = g.state("tap");
  EXPECT_TRUE(r.changed);
  EXPECT_EQ(r.phase.id, bison::key_t{"performed"}.id);
  EXPECT_FLOAT_EQ(r.x, 0.5f);
  EXPECT_FLOAT_EQ(r.y, 0.5f);
}

TEST(GestureRecognizerTest, TapDoesNotFireIfMovedTooFar) {
  gesture_recognizer g;
  g.update({{1, 0.5f, 0.5f}}, kT0);
  g.update({{1, 0.6f, 0.5f}}, kT0 + 50ms); // 0.1 movement, past tap's threshold
  g.update({}, kT0 + 100ms);

  EXPECT_FALSE(g.state("tap").changed);
}

TEST(GestureRecognizerTest, TapDoesNotFireIfTooSlow) {
  gesture_recognizer g;
  g.update({{1, 0.5f, 0.5f}}, kT0);
  g.update({{1, 0.5f, 0.5f}}, kT0 + 400ms); // stationary, but too slow for tap
  g.update({}, kT0 + 400ms);               // and short of long_press's 500ms

  EXPECT_FALSE(g.state("tap").changed);
  EXPECT_FALSE(g.state("long_press").changed);
}

// ── long_press ───────────────────────────────────────────────────────────

TEST(GestureRecognizerTest, LongPressFiresAfterHoldingStationary) {
  gesture_recognizer g;
  g.update({{1, 0.3f, 0.4f}}, kT0);
  g.update({{1, 0.3f, 0.4f}}, kT0 + 300ms);
  EXPECT_FALSE(g.state("long_press").changed);

  g.update({{1, 0.3f, 0.4f}}, kT0 + 500ms);
  EXPECT_TRUE(g.state("long_press").changed);
  EXPECT_EQ(g.state("long_press").phase.id, bison::key_t{"performed"}.id);
  EXPECT_FLOAT_EQ(g.state("long_press").x, 0.3f);
  EXPECT_FLOAT_EQ(g.state("long_press").y, 0.4f);

  // Fires once, not every subsequent tick.
  g.update({{1, 0.3f, 0.4f}}, kT0 + 600ms);
  EXPECT_FALSE(g.state("long_press").changed);
}

// ── pan ──────────────────────────────────────────────────────────────────

TEST(GestureRecognizerTest, PanStartsPerformsThenCancelsOnLift) {
  gesture_recognizer g;
  g.update({{1, 0.5f, 0.5f}}, kT0);
  EXPECT_FALSE(g.state("pan").changed);

  g.update({{1, 0.55f, 0.5f}}, kT0 + 20ms); // 0.05 movement, past 0.01 threshold
  ASSERT_TRUE(g.state("pan").changed);
  EXPECT_EQ(g.state("pan").phase.id, bison::key_t{"started"}.id);
  EXPECT_NEAR(g.state("pan").value_x, 0.05f, 1e-5f);

  g.update({{1, 0.6f, 0.5f}}, kT0 + 40ms);
  ASSERT_TRUE(g.state("pan").changed);
  EXPECT_EQ(g.state("pan").phase.id, bison::key_t{"performed"}.id);
  EXPECT_NEAR(g.state("pan").delta_x, 0.05f, 1e-5f);
  EXPECT_NEAR(g.state("pan").value_x, 0.1f, 1e-5f);

  g.update({}, kT0 + 60ms);
  ASSERT_TRUE(g.state("pan").changed);
  EXPECT_EQ(g.state("pan").phase.id, bison::key_t{"canceled"}.id);
}

// ── swipe ────────────────────────────────────────────────────────────────

TEST(GestureRecognizerTest, SwipeFiresOnFastLongMove) {
  gesture_recognizer g;
  g.update({{1, 0.1f, 0.5f}}, kT0);
  g.update({{1, 0.4f, 0.5f}}, kT0 + 50ms); // 0.3 right, fast
  g.update({}, kT0 + 100ms);

  const gesture_result& r = g.state("swipe");
  ASSERT_TRUE(r.changed);
  EXPECT_EQ(r.phase.id, bison::key_t{"performed"}.id);
  EXPECT_EQ(r.direction.id, bison::key_t{"right"}.id);
  EXPECT_GT(r.speed, 0.0f);
}

TEST(GestureRecognizerTest, SwipeDirectionsResolveFromDominantAxis) {
  struct Case {
    float dx, dy;
    const char* expected;
  };
  const Case cases[] = {
      {0.3f, 0.0f, "right"},
      {-0.3f, 0.0f, "left"},
      {0.0f, 0.3f, "down"},
      {0.0f, -0.3f, "up"},
  };
  for (const auto& c : cases) {
    gesture_recognizer g;
    g.update({{1, 0.5f, 0.5f}}, kT0);
    g.update({{1, 0.5f + c.dx, 0.5f + c.dy}}, kT0 + 50ms);
    g.update({}, kT0 + 100ms);
    EXPECT_EQ(g.state("swipe").direction.id, bison::key_t{c.expected}.id) << c.expected;
  }
}

// ── pinch / rotate ───────────────────────────────────────────────────────

TEST(GestureRecognizerTest, PinchScaleTracksInterFingerDistance) {
  gesture_recognizer g;
  g.update({{1, 0.4f, 0.5f}, {2, 0.6f, 0.5f}}, kT0); // distance 0.2, "started"
  ASSERT_TRUE(g.state("pinch").changed);
  EXPECT_EQ(g.state("pinch").phase.id, bison::key_t{"started"}.id);
  EXPECT_FLOAT_EQ(g.state("pinch").scale, 1.0f);

  g.update({{1, 0.3f, 0.5f}, {2, 0.7f, 0.5f}}, kT0 + 20ms); // distance 0.4 -> 2x
  ASSERT_TRUE(g.state("pinch").changed);
  EXPECT_EQ(g.state("pinch").phase.id, bison::key_t{"performed"}.id);
  EXPECT_NEAR(g.state("pinch").scale, 2.0f, 1e-4f);
  EXPECT_NEAR(g.state("pinch").delta_scale, 2.0f, 1e-4f);

  g.update({}, kT0 + 40ms);
  EXPECT_EQ(g.state("pinch").phase.id, bison::key_t{"canceled"}.id);
}

TEST(GestureRecognizerTest, RotateTracksInterFingerAngle) {
  gesture_recognizer g;
  // Horizontal pair (angle 0).
  g.update({{1, 0.4f, 0.5f}, {2, 0.6f, 0.5f}}, kT0);
  EXPECT_FLOAT_EQ(g.state("rotate").rotation, 0.0f);

  // Rotate the pair 90 degrees -- now vertical.
  g.update({{1, 0.5f, 0.4f}, {2, 0.5f, 0.6f}}, kT0 + 20ms);
  ASSERT_TRUE(g.state("rotate").changed);
  EXPECT_NEAR(g.state("rotate").rotation, static_cast<float>(M_PI_2), 1e-3f);
}

// ── single-finger candidacy aborted by a second finger ──────────────────

TEST(GestureRecognizerTest, SecondFingerAbortsPanWithoutTapOrSwipe) {
  gesture_recognizer g;
  g.update({{1, 0.5f, 0.5f}}, kT0);
  g.update({{1, 0.55f, 0.5f}}, kT0 + 20ms); // pan started
  ASSERT_TRUE(g.state("pan").changed);

  g.update({{1, 0.55f, 0.5f}, {2, 0.7f, 0.5f}}, kT0 + 40ms); // second finger arrives
  EXPECT_EQ(g.state("pan").phase.id, bison::key_t{"canceled"}.id);
  EXPECT_FALSE(g.state("tap").changed);
  EXPECT_FALSE(g.state("swipe").changed);
}

// ── unknown gesture type ─────────────────────────────────────────────────

TEST(GestureRecognizerTest, StateForUnknownTypeReturnsDefault) {
  gesture_recognizer g;
  const gesture_result& r = g.state("not_a_real_gesture");
  EXPECT_FALSE(r.changed);
  EXPECT_FLOAT_EQ(r.scale, 1.0f);
}
