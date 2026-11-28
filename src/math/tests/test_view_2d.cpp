// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/view_2d.hpp"

using bdg::genie::rect;
using bdg::genie::vec2;
using bdg::genie::view_2d;

namespace {
constexpr float kEps = 1e-4f;

view_2d sample_view() {
  return view_2d{{30.0f, -20.0f}, 2.0f, {800.0f, 600.0f}, {10.0f, 5.0f}};
}
} // namespace

TEST(View2dTest, ToScreenMatchesLegacyFormula) {
  view_2d v = sample_view();
  vec2 p{100.0f, 50.0f};
  vec2 s = v.to_screen(p);
  EXPECT_FLOAT_EQ(s.x, (p.x - 30.0f) * 2.0f + 400.0f + 10.0f);
  EXPECT_FLOAT_EQ(s.y, (p.y + 20.0f) * 2.0f + 300.0f + 5.0f);
}

TEST(View2dTest, ToWorldInvertsToScreen) {
  view_2d v = sample_view();
  vec2 p{-123.5f, 77.25f};
  vec2 back = v.to_world(v.to_screen(p));
  EXPECT_NEAR(back.x, p.x, kEps);
  EXPECT_NEAR(back.y, p.y, kEps);
}

TEST(View2dTest, VisibleRectCoversViewport) {
  view_2d v = sample_view();
  rect r = v.visible_rect();
  vec2 tl = v.to_screen(r.min);
  vec2 br = v.to_screen(r.max);
  EXPECT_NEAR(tl.x, v.origin.x, kEps);
  EXPECT_NEAR(tl.y, v.origin.y, kEps);
  EXPECT_NEAR(br.x, v.origin.x + v.size.x, kEps);
  EXPECT_NEAR(br.y, v.origin.y + v.size.y, kEps);
}

TEST(View2dTest, ToClipMapsCornersToUnitSquare) {
  view_2d v = sample_view();
  rect r = v.visible_rect();
  vec2 tl = v.to_clip(r.min);
  vec2 br = v.to_clip(r.max);
  EXPECT_NEAR(tl.x, -1.0f, kEps);
  EXPECT_NEAR(tl.y, -1.0f, kEps);
  EXPECT_NEAR(br.x, 1.0f, kEps);
  EXPECT_NEAR(br.y, 1.0f, kEps);
}

TEST(View2dTest, ForScaleHalvesMotionAtScaleHalf) {
  view_2d base = sample_view();
  view_2d moved = base;
  moved.camera = moved.camera + vec2{40.0f, 0.0f};
  vec2 p{0.0f, 0.0f};
  float base_shift = base.to_screen(p).x - moved.to_screen(p).x;
  float far_shift = base.for_scale(0.5f).to_screen(p).x - moved.for_scale(0.5f).to_screen(p).x;
  EXPECT_NEAR(base_shift, 40.0f * 2.0f, kEps);
  EXPECT_NEAR(far_shift, 40.0f * 2.0f * 0.5f, kEps);
}

TEST(View2dTest, ForScaleKeepsCameraCentreFixed) {
  view_2d v = sample_view().for_scale(0.25f);
  vec2 s = v.to_screen(v.camera);
  EXPECT_NEAR(s.x, v.origin.x + v.size.x * 0.5f, kEps);
  EXPECT_NEAR(s.y, v.origin.y + v.size.y * 0.5f, kEps);
}

TEST(View2dTest, FixedToCameraIgnoresCameraPosition) {
  view_2d a = sample_view();
  view_2d b = a;
  b.camera = vec2{500.0f, 900.0f};
  vec2 p{12.0f, 34.0f};
  vec2 sa = a.fixed_to_camera().to_screen(p);
  vec2 sb = b.fixed_to_camera().to_screen(p);
  EXPECT_FLOAT_EQ(sa.x, sb.x);
  EXPECT_FLOAT_EQ(sa.y, sb.y);
  EXPECT_FLOAT_EQ(a.fixed_to_camera().zoom, a.zoom);
}
