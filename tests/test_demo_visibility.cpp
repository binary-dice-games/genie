// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_visibility.cpp
 * @brief Screenshot regression test of the visibility demo
 *        (spec/52_visibility): the fog of war's three states and a sight
 *        target that is drawn only while seen, on both SDL3 backends.
 *
 * The demo's eyes glance right and then turn up, so a late frame holds floor
 * that is visible (above the hero), explored (to the right) and never seen
 * (to the left); the stalker stands to the lower right.
 */
#include <gtest/gtest.h>

#define STB_IMAGE_IMPLEMENTATION
#include "demo_screenshot.hpp"

#include <algorithm>
#include <cstdlib>

namespace {

using demo_screenshot::image;
using demo_screenshot::render;

/// Mean colour of a 40x25 box.
struct rgb {
  double r = 0, g = 0, b = 0;
  double sum() const { return r + g + b; }
};

/// The box whose top-left corner is at (x, y) of a 640x480 frame. The camera
/// frames by height, so other sizes scale about the centre.
rgb box(const image& img, int x, int y) {
  const double k = img.h / 480.0;
  const int x0 = static_cast<int>(img.w / 2.0 + (x - 320) * k);
  const int y0 = static_cast<int>(img.h / 2.0 + (y - 240) * k);
  const int x1 = x0 + static_cast<int>(40 * k), y1 = y0 + static_cast<int>(25 * k);
  rgb sum;
  int n = 0;
  for (int py = std::max(y0, 0); py < std::min(y1, img.h); ++py)
    for (int px = std::max(x0, 0); px < std::min(x1, img.w); ++px, ++n) {
      const uint8_t* p = img.px(px, py);
      sum.r += p[0];
      sum.g += p[1];
      sum.b += p[2];
    }
  if (n) {
    sum.r /= n;
    sum.g /= n;
    sum.b /= n;
  }
  return sum;
}

/// Pixels of the stalker's red tint.
int red_pixels(const image& img) {
  int n = 0;
  for (int y = 0; y < img.h; ++y)
    for (int x = 0; x < img.w; ++x) {
      const uint8_t* p = img.px(x, y);
      if (p[0] > 70 && p[1] < p[0] * 2 / 5 && p[2] < p[0] * 2 / 5)
        ++n;
    }
  return n;
}

class DemoVisibilityTest : public ::testing::TestWithParam<const char*> {};

} // namespace

TEST_P(DemoVisibilityTest, FogShowsThreeStatesAndTheStalkerOnlyWhileSeen) {
  // The scene opens with a short glance: held for the first picture, long
  // over in the second. gflags keeps the last value of a repeated flag.
  const std::string glancing = demo_screenshot::edited_project(GetParam(), "assets/scripts/demos/visibility.py",
      {{"glance_hold: int = Param(20,", "glance_hold: int = Param(1000000,"}});
  auto early = render(GetParam(), "visibility", "--max_fps=60 --exit_after_frames=10", "early", glancing, true);
  if (!early.available)
    GTEST_SKIP() << early.why;
  // The door opens and closes a few times meanwhile (it hides no sampled spot).
  const std::string looking = demo_screenshot::edited_project(std::string(GetParam()) + "_late",
      "assets/scripts/demos/visibility.py", {{"door_period: float = Param(4.0,", "door_period: float = Param(0.25,"}});
  auto late = render(GetParam(), "visibility", "--max_fps=60 --exit_after_frames=100", "late", looking, true);
  ASSERT_TRUE(late.available) << late.why;

  // Visible floor keeps its brown.
  const rgb visible = box(late.img, 300, 260);
  EXPECT_GT(visible.r, visible.b + 15);
  // Never-seen ground is black.
  EXPECT_LT(box(late.img, 60, 300).sum(), 6.0);
  // Explored ground is there, but grey and dimmer than visible ground.
  const rgb explored = box(late.img, 540, 265);
  EXPECT_GT(explored.sum(), 30.0);
  EXPECT_LT(explored.sum(), visible.sum());
  EXPECT_NEAR(explored.r, explored.b, 6.0);
  // A wall to the right: seen early, only remembered late.
  EXPECT_GT(box(early.img, 560, 250).sum(), 1.5 * box(late.img, 560, 250).sum());

  // The stalker is drawn while the glance covers it and not afterwards.
  EXPECT_GT(red_pixels(early.img), red_pixels(late.img) + 60);
}

TEST_P(DemoVisibilityTest, MemoryLightShowsRememberedGroundWithoutItsLight) {
  const std::string meta = "assets/postfx/fog_of_war.meta";
  const std::string args = "--max_fps=60 --exit_after_frames=100";
  auto lit = render(GetParam(), "visibility", args, "memory_lit", GENIE_DEMO_PROJECT_DIR, true);
  if (!lit.available)
    GTEST_SKIP() << lit.why;
  const std::string project = demo_screenshot::edited_project(std::string(GetParam()) + "_memory", meta,
      {{"\"name\": \"memory_light\",\n      \"component_count\": 1,\n      \"default_value\": [\n        0.0",
          "\"name\": \"memory_light\",\n      \"component_count\": 1,\n      \"default_value\": [\n        1.0"}});
  auto unlit = render(GetParam(), "visibility", args, "memory_unlit", project, true);
  ASSERT_TRUE(unlit.available) << unlit.why;
  // Remembered ground is brighter and still gray; the rest stays.
  const rgb before = box(lit.img, 540, 265), after = box(unlit.img, 540, 265);
  EXPECT_GT(after.sum(), before.sum() * 1.2);
  EXPECT_NEAR(after.r, after.b, 12.0);
  EXPECT_LT(box(unlit.img, 60, 300).sum(), 6.0);
  EXPECT_NEAR(box(unlit.img, 300, 260).sum(), box(lit.img, 300, 260).sum(), 12.0);
}

INSTANTIATE_TEST_SUITE_P(Backends, DemoVisibilityTest, ::testing::Values("sdl3_gpu", "sdl3_gl"));
