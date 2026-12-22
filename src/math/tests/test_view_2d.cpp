// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/view_2d.hpp"

#include <cmath>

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

// ── Ground perspective (spec/49_fake_perspective/DESIGN.md) ──────────────────

namespace {
view_2d tilted_view(float strength = 0.3f) {
  view_2d v = sample_view();
  v.perspective = strength;
  return v;
}
} // namespace

TEST(View2dPerspectiveTest, ZeroStrengthIsOrthographic) {
  view_2d flat = sample_view();
  view_2d zero = flat;
  zero.perspective = 0.0f;
  const vec2 p{-40.0f, 310.0f};
  EXPECT_EQ(zero.to_screen(p).x, flat.to_screen(p).x);
  EXPECT_EQ(zero.to_screen(p).y, flat.to_screen(p).y);
  EXPECT_EQ(zero.scale_at(p.y), 1.0f);
  const vec2 a = zero.to_screen_upright({0.0f, 0.0f}, p);
  EXPECT_NEAR(a.x, flat.to_screen(p).x, kEps);
  EXPECT_NEAR(a.y, flat.to_screen(p).y, kEps);
}

TEST(View2dPerspectiveTest, FocusPointIsUnchanged) {
  const view_2d v = tilted_view();
  const vec2 s = v.to_screen(v.camera);
  EXPECT_NEAR(s.x, v.origin.x + v.size.x * 0.5f, kEps);
  EXPECT_NEAR(s.y, v.origin.y + v.size.y * 0.5f, kEps);
  EXPECT_NEAR(v.scale_at(v.camera.y), 1.0f, kEps);
}

TEST(View2dPerspectiveTest, ToWorldInvertsToScreen) {
  const view_2d v = tilted_view(0.5f);
  for (vec2 p : {vec2{-123.5f, 77.25f}, vec2{200.0f, -150.0f}, vec2{30.0f, 90.0f}}) {
    const vec2 back = v.to_world(v.to_screen(p));
    EXPECT_NEAR(back.x, p.x, 1e-3f);
    EXPECT_NEAR(back.y, p.y, 1e-3f);
  }
}

TEST(View2dPerspectiveTest, ScaleIsOnePlusSAtBottomAndOneMinusSAtTop) {
  const view_2d v = tilted_view(0.3f);
  const float bottom_y = v.to_world({v.origin.x + v.size.x * 0.5f, v.origin.y + v.size.y}).y;
  const float top_y = v.to_world({v.origin.x + v.size.x * 0.5f, v.origin.y}).y;
  EXPECT_NEAR(v.scale_at(bottom_y), 1.3f, 1e-3f);
  EXPECT_NEAR(v.scale_at(top_y), 0.7f, 1e-3f);
}

TEST(View2dPerspectiveTest, FartherRowsAreSmallerAndHigherOnScreen) {
  const view_2d v = tilted_view();
  const vec2 near_a = v.to_screen({0.0f, 100.0f});
  const vec2 near_b = v.to_screen({50.0f, 100.0f});
  const vec2 far_a = v.to_screen({0.0f, -100.0f});
  const vec2 far_b = v.to_screen({50.0f, -100.0f});
  EXPECT_GT(near_a.y, far_a.y);
  EXPECT_GT(near_b.x - near_a.x, far_b.x - far_a.x);
  EXPECT_NEAR(near_a.y, near_b.y, kEps); // a world row stays a screen row
}

TEST(View2dPerspectiveTest, RowsConvergeOnOneVanishingPoint) {
  // Two vertical world lines meet where their screen lines cross: x = +-100
  // must converge at the same screen y (the horizon) at the same x.
  const view_2d v = tilted_view(0.4f);
  const float far_t = -1.0e7f;
  const vec2 l = v.to_screen({-100.0f + v.camera.x, v.camera.y + far_t});
  const vec2 r = v.to_screen({100.0f + v.camera.x, v.camera.y + far_t});
  EXPECT_NEAR(l.x, r.x, 0.5f);
  EXPECT_NEAR(l.y, r.y, 0.5f);
}

TEST(View2dPerspectiveTest, UprightBaseLandsOnItsGroundPoint) {
  const view_2d v = tilted_view();
  const vec2 base{60.0f, 120.0f};
  const vec2 s = v.to_screen_upright(base, base);
  const vec2 g = v.to_screen(base);
  EXPECT_NEAR(s.x, g.x, kEps);
  EXPECT_NEAR(s.y, g.y, kEps);
}

TEST(View2dPerspectiveTest, UprightHeightIsInWorldUnitsAndTopsLeanOutward) {
  const view_2d v = tilted_view();
  const vec2 base{-60.0f, 100.0f}; // left of the camera column
  const vec2 foot = v.to_screen_upright(base, base);
  const vec2 head = v.to_screen_upright(base, {base.x, base.y - 40.0f});
  const float k = v.zoom * v.scale_at(base.y);
  EXPECT_NEAR(foot.y - head.y, 40.0f * k, 1e-3f); // height keeps world units
  EXPECT_LT(head.x, foot.x) << "the top of a wall on the left leans left";
  const vec2 right_foot = v.to_screen_upright({60.0f, 100.0f}, {60.0f, 100.0f});
  const vec2 right_head = v.to_screen_upright({60.0f, 100.0f}, {60.0f, 60.0f});
  EXPECT_GT(right_head.x, right_foot.x) << "and one on the right leans right";
}

TEST(View2dPerspectiveTest, ZeroLeanKeepsVerticalsParallelToTheScreen) {
  view_2d v = tilted_view();
  v.lean = 0.0f;
  const vec2 base{-60.0f, 100.0f};
  const vec2 foot = v.to_screen_upright(base, base);
  const vec2 head = v.to_screen_upright(base, {base.x, base.y - 40.0f});
  EXPECT_NEAR(head.x, foot.x, kEps);
  EXPECT_NEAR(foot.y - head.y, 40.0f * v.zoom * v.scale_at(base.y), 1e-3f);
  const vec2 back = v.to_world_upright(base, head);
  EXPECT_NEAR(back.y, base.y - 40.0f, 1e-3f);
  v.lean = 0.5f; // half way between none and the full lean
  const float half = v.to_screen_upright(base, {base.x, base.y - 40.0f}).x - foot.x;
  v.lean = 1.0f;
  const float full = v.to_screen_upright(base, {base.x, base.y - 40.0f}).x - foot.x;
  EXPECT_LT(full, 0.0f);
  EXPECT_LT(full, half); // (x is 1 / depth, so not exactly half)
  EXPECT_LT(half, 0.0f);
}

TEST(View2dPerspectiveTest, FloorPivotSharesTheBottomBoxsBaseForAStack) {
  // A box standing on another is the same upright object from the bottom
  // box's base: its screen point equals the point of a taller single wall.
  const view_2d v = tilted_view();
  const vec2 base{-60.0f, 100.0f};
  const vec2 stacked = v.to_screen_upright(base, {-60.0f, 100.0f - 32.0f - 8.0f});
  const vec2 tall = v.to_screen_upright(base, {-60.0f, 60.0f});
  EXPECT_NEAR(stacked.x, tall.x, kEps);
  EXPECT_NEAR(stacked.y, tall.y, kEps);
}

TEST(View2dPerspectiveTest, WallRowSharesTheFloorsBottomLine) {
  // The tilemap rule (DESIGN 3.4): a wall billboard based at the bottom-centre
  // of a cell has its feet on the floor tile's bottom edge, and the edges of
  // neighbouring walls in the row coincide.
  const view_2d v = tilted_view(0.5f);
  const float cell = 32.0f;
  const float bottom = 80.0f;
  float prev_right = 0.0f;
  for (int i = 0; i < 4; ++i) {
    const float x0 = -64.0f + cell * float(i);
    const vec2 base{x0 + cell * 0.5f, bottom};
    const vec2 left = v.to_screen_upright(base, {x0, bottom});
    const vec2 right = v.to_screen_upright(base, {x0 + cell, bottom});
    const vec2 floor_left = v.to_screen({x0, bottom});
    const vec2 floor_right = v.to_screen({x0 + cell, bottom});
    EXPECT_NEAR(left.x, floor_left.x, 1e-3f);
    EXPECT_NEAR(left.y, floor_left.y, 1e-3f);
    EXPECT_NEAR(right.x, floor_right.x, 1e-3f);
    EXPECT_NEAR(right.y, floor_right.y, 1e-3f);
    if (i > 0)
      EXPECT_NEAR(left.x, prev_right, 1e-3f);
    prev_right = right.x;
  }
}

TEST(View2dPerspectiveTest, VisibleRectContainsEveryVisibleGroundPoint) {
  const view_2d v = tilted_view(0.6f);
  const rect r = v.visible_rect();
  for (vec2 s : {vec2{v.origin.x, v.origin.y}, vec2{v.origin.x + v.size.x, v.origin.y},
           vec2{v.origin.x, v.origin.y + v.size.y}, vec2{v.origin.x + v.size.x, v.origin.y + v.size.y}}) {
    const vec2 w = v.to_world(s);
    EXPECT_GE(w.x, r.min.x);
    EXPECT_LE(w.x, r.max.x);
    EXPECT_GE(w.y, r.min.y);
    EXPECT_LE(w.y, r.max.y);
  }
}

TEST(View2dPerspectiveTest, ScreenSpaceViewsAreNotTilted) {
  const view_2d v = tilted_view();
  EXPECT_EQ(v.fixed_to_camera().perspective, 0.0f);
  EXPECT_EQ(v.for_scale(0.5f).perspective, v.perspective);
}

TEST(View2dPerspectiveTest, HorizonClampsInsteadOfDividingByZero) {
  const view_2d v = tilted_view(0.9f);
  const vec2 s = v.to_screen({0.0f, -1.0e9f});
  EXPECT_TRUE(std::isfinite(s.x));
  EXPECT_TRUE(std::isfinite(s.y));
}

TEST(View2dPerspectiveTest, ToWorldUprightInvertsToScreenUpright) {
  const view_2d v = tilted_view(0.5f);
  const vec2 base{40.0f, 130.0f};
  for (vec2 p : {vec2{base.x + 12.0f, base.y - 70.0f}, vec2{base.x - 30.0f, base.y + 5.0f}, base}) {
    const vec2 back = v.to_world_upright(base, v.to_screen_upright(base, p));
    EXPECT_NEAR(back.x, p.x, 1e-3f);
    EXPECT_NEAR(back.y, p.y, 1e-3f);
  }
}

TEST(View2dPerspectiveTest, PickingAnUprightPointDiffersFromPickingTheGround) {
  // A screen point above an object's feet is on the object (upright inverse)
  // but over farther ground (ground inverse): the two must not be confused.
  const view_2d v = tilted_view(0.5f);
  const vec2 base{0.0f, 100.0f};
  const vec2 head = v.to_screen_upright(base, {0.0f, 100.0f - 40.0f});
  EXPECT_NEAR(v.to_world_upright(base, head).y, 60.0f, 1e-3f);
  EXPECT_GT(std::fabs(v.to_world(head).y - 60.0f), 5.0f); // the ground under that pixel is elsewhere
}

// ── View direction (spec/53_view_directions/DESIGN.md) ───────────────────────

namespace {
using bdg::genie::view_heading;
constexpr view_heading kHeadings[] = {
    view_heading::north, view_heading::east, view_heading::south, view_heading::west};

view_2d turned_view(view_heading heading, float strength = 0.0f) {
  view_2d v = tilted_view(strength);
  v.heading = heading;
  return v;
}
} // namespace

TEST(View2dHeadingTest, EachDirectionPutsItsWorldAxisUpOnScreen) {
  const vec2 up[] = {{0.0f, -10.0f}, {10.0f, 0.0f}, {0.0f, 10.0f}, {-10.0f, 0.0f}};
  for (int i = 0; i < 4; ++i) {
    const view_2d v = turned_view(kHeadings[i]);
    const vec2 centre = v.to_screen(v.camera);
    const vec2 s = v.to_screen(v.camera + up[i]);
    EXPECT_NEAR(s.x, centre.x, kEps) << i;
    EXPECT_NEAR(s.y, centre.y - 10.0f * v.zoom, kEps) << i;
  }
}

TEST(View2dHeadingTest, ToWorldInvertsToScreenInEveryDirection) {
  for (float strength : {0.0f, 0.5f})
    for (view_heading h : kHeadings) {
      const view_2d v = turned_view(h, strength);
      const vec2 p{-23.5f, 77.25f};
      const vec2 back = v.to_world(v.to_screen(p));
      EXPECT_NEAR(back.x, p.x, 1e-3f);
      EXPECT_NEAR(back.y, p.y, 1e-3f);
    }
}

TEST(View2dHeadingTest, BillboardOffsetsDoNotTurn) {
  for (float strength : {0.0f, 0.4f})
    for (view_heading h : kHeadings) {
      const view_2d v = turned_view(h, strength);
      const vec2 base{40.0f, 30.0f};
      const vec2 foot = v.to_screen_upright(base, base);
      const vec2 ground = v.to_screen(base);
      EXPECT_NEAR(foot.x, ground.x, kEps);
      EXPECT_NEAR(foot.y, ground.y, kEps);
      const vec2 head = v.to_screen_upright(base, {base.x, base.y - 20.0f});
      EXPECT_LT(head.y, foot.y) << "height is screen up in every direction";
      const vec2 right = v.to_screen_upright(base, {base.x + 20.0f, base.y});
      EXPECT_GT(right.x, foot.x) << "offsets are screen right";
      const vec2 back = v.to_world_upright(base, v.to_screen_upright(base, {base.x + 7.0f, base.y - 9.0f}));
      EXPECT_NEAR(back.x, base.x + 7.0f, 1e-3f);
      EXPECT_NEAR(back.y, base.y - 9.0f, 1e-3f);
    }
}

TEST(View2dHeadingTest, VisibleRectContainsTheScreenCorners) {
  for (float strength : {0.0f, 0.6f})
    for (view_heading h : kHeadings) {
      const view_2d v = turned_view(h, strength);
      const rect r = v.visible_rect();
      for (vec2 s : {v.origin, vec2{v.origin.x + v.size.x, v.origin.y}, vec2{v.origin.x, v.origin.y + v.size.y},
               v.origin + v.size}) {
        const vec2 w = v.to_world(s);
        EXPECT_GE(w.x, r.min.x - 1e-3f);
        EXPECT_LE(w.x, r.max.x + 1e-3f);
        EXPECT_GE(w.y, r.min.y - 1e-3f);
        EXPECT_LE(w.y, r.max.y + 1e-3f);
      }
    }
}

TEST(View2dHeadingTest, ParallaxKeepsTheHeadingAndScreenSpaceDropsIt) {
  const view_2d v = turned_view(view_heading::west);
  EXPECT_EQ(v.for_scale(0.5f).heading, view_heading::west);
  EXPECT_EQ(v.fixed_to_camera().heading, view_heading::north);
  EXPECT_FALSE(v.is_identity());
  EXPECT_TRUE(v.fixed_to_camera().is_identity());
}

TEST(View2dHeadingTest, ViewTransformDrawsThroughANorthViewExactlyAsTheTurnedView) {
  const bdg::genie::transform2d world = bdg::genie::transform2d::from_trs({70.0f, 40.0f}, 0.3f, {2.0f, 1.0f});
  const vec2 floor{3.0f, 8.0f};
  for (float strength : {0.0f, 0.4f})
    for (view_heading h : kHeadings) {
      const view_2d v = turned_view(h, strength);
      const view_2d north = v.facing_north();
      const vec2 local{-5.0f, -11.0f};
      // Flat: the point turns with the ground.
      const vec2 flat = north.to_screen(v.view_transform(world, false).apply(local));
      const vec2 flat_direct = v.to_screen(world.apply(local));
      EXPECT_NEAR(flat.x, flat_direct.x, 1e-2f);
      EXPECT_NEAR(flat.y, flat_direct.y, 1e-2f);
      // Upright: only the floor point turns.
      const bdg::genie::transform2d t = v.view_transform(world, true, floor);
      const vec2 up = north.to_screen_upright(t.apply(floor), t.apply(local));
      const vec2 offset = world.apply(local) - world.apply(floor);
      const vec2 up_direct = v.to_screen_upright(world.apply(floor), world.apply(floor) + offset);
      EXPECT_NEAR(up.x, up_direct.x, 1e-2f);
      EXPECT_NEAR(up.y, up_direct.y, 1e-2f);
    }
}

// -- Side pitch and lift (spec/55_side_view/DESIGN.md section 3.1) ----------

namespace genie = bdg::genie;

namespace {
genie::view_2d side_view(float perspective) {
  genie::view_2d v;
  v.camera = {100.0f, 50.0f};
  v.zoom = 2.0f;
  v.size = {640.0f, 480.0f};
  v.pitch = genie::view_pitch::side;
  v.perspective = perspective;
  v.horizon = 64.0f;
  return v;
}
} // namespace

TEST(View2dSideTest, HeightIsScreenUpAndDepthDoesNotShowWithoutPerspective) {
  const genie::view_2d v = side_view(0.0f);
  for (const float depth : {20.0f, 50.0f, 90.0f}) {
    const genie::vec2 base{110.0f, depth};
    const genie::vec2 foot = v.to_screen(base);
    EXPECT_FLOAT_EQ(foot.x, 340.0f);
    EXPECT_FLOAT_EQ(foot.y, 240.0f); // the camera's height is mid screen
    EXPECT_FLOAT_EQ(v.to_screen_upright(base, {110.0f, depth - 16.0f}).y, 240.0f - 32.0f);
  }
}

TEST(View2dSideTest, PerspectiveShrinksFarRowsAndShowsTheFloorBelowTheHorizon) {
  const genie::view_2d v = side_view(0.3f);
  // The camera's own depth row is drawn as without perspective.
  EXPECT_FLOAT_EQ(v.to_screen({110.0f, 50.0f}).x, 340.0f);
  EXPECT_FLOAT_EQ(v.to_screen({110.0f, 50.0f}).y, 240.0f);
  const genie::vec2 far_point = v.to_screen({110.0f, 10.0f}), near_point = v.to_screen({110.0f, 90.0f});
  EXPECT_LT(far_point.x, 340.0f);
  EXPECT_GT(near_point.x, 340.0f);
  EXPECT_LT(far_point.y, near_point.y); // the floor runs up toward the horizon
}

TEST(View2dSideTest, UprightPointsRoundTripInEveryHeading) {
  for (const float perspective : {0.0f, 0.4f}) {
    for (const auto heading : {genie::view_heading::north, genie::view_heading::east, genie::view_heading::south,
             genie::view_heading::west}) {
      genie::view_2d v = side_view(perspective);
      v.heading = heading;
      v.lift = 12.0f;
      const genie::vec2 base{130.0f, 40.0f};
      // `to_screen_upright` takes points offset from the base in view axes.
      const genie::vec2 point{137.0f, 16.0f};
      const genie::vec2 back = v.to_world_upright(base, v.to_screen_upright(base, point));
      EXPECT_NEAR(back.x, point.x, 1e-3f);
      EXPECT_NEAR(back.y, point.y, 1e-3f);
    }
  }
}

TEST(View2dSideTest, LiftRaisesATopView) {
  genie::view_2d v = side_view(0.0f);
  v.pitch = genie::view_pitch::top;
  const genie::vec2 ground = v.to_screen({110.0f, 60.0f});
  v.lift = 16.0f;
  EXPECT_FLOAT_EQ(v.to_screen({110.0f, 60.0f}).y, ground.y - 32.0f);
  EXPECT_FALSE(v.is_identity());
  EXPECT_TRUE(v.fixed_to_camera().is_identity());
}

TEST(View2dPlaneTest, PointOnAFloorLevelInvertsTheProjectionInEveryHeading) {
  for (const float perspective : {0.0f, 0.35f}) {
    for (const auto heading : {genie::view_heading::north, genie::view_heading::east, genie::view_heading::south,
             genie::view_heading::west}) {
      genie::view_2d v{{100.0f, 50.0f}, 2.0f, {640.0f, 480.0f}, {7.0f, 3.0f}, perspective, 1.0f, heading};
      v.lift = 5.0f;
      for (const float z : {0.0f, 48.0f}) {
        const genie::vec2 ground{130.0f, 80.0f};
        const genie::vec2 screen = v.to_screen_upright(ground, {ground.x, ground.y - z});
        const auto back = v.point_on_floor(screen, z);
        ASSERT_TRUE(back.has_value());
        EXPECT_NEAR(back->x, ground.x, 1e-2f);
        EXPECT_NEAR(back->y, ground.y, 1e-2f);
      }
    }
  }
}

TEST(View2dPlaneTest, PointOnARowInvertsTheSideProjection) {
  for (const float perspective : {0.0f, 0.35f}) {
    for (const auto heading : {genie::view_heading::north, genie::view_heading::east}) {
      genie::view_2d v{{100.0f, 50.0f}, 2.0f, {640.0f, 480.0f}, {}, perspective, 1.0f, heading};
      v.pitch = genie::view_pitch::side;
      v.horizon = 64.0f;
      v.lift = -10.0f;
      const genie::vec2 ground{130.0f, 20.0f};
      const float z = 40.0f, row = v.turn(ground).y;
      const genie::vec2 on = v.point_on_row(v.to_screen_upright(ground, {ground.x, ground.y - z}), row);
      EXPECT_NEAR(on.x, v.turn(ground).x, 1e-2f);
      EXPECT_NEAR(on.y, z, 1e-2f);
    }
  }
}

TEST(View2dPlaneTest, AStandingViewMapsPointsOfABillboard) {
  genie::view_2d v{{0.0f, 0.0f}, 1.0f, {200.0f, 200.0f}};
  v.pitch = genie::view_pitch::side;
  v.stand = genie::vec2{10.0f, 40.0f};
  // The base's depth row does not show; 8 units above it is 8 pixels up.
  EXPECT_FLOAT_EQ(v.to_screen({10.0f, 32.0f}).y, 100.0f - 8.0f);
  const genie::vec2 back = v.to_world(v.to_screen({14.0f, 32.0f}));
  EXPECT_NEAR(back.x, 14.0f, 1e-3f);
  EXPECT_NEAR(back.y, 32.0f, 1e-3f);
}

// ── Isometric views (spec/61_isometric_view) ────────────────────────────────

namespace {
constexpr genie::view_heading kQuarters[] = {genie::view_heading::north, genie::view_heading::east,
    genie::view_heading::south, genie::view_heading::west};

view_2d isometric_view(genie::view_heading direction, float perspective = 0.0f) {
  view_2d v{{100.0f, 50.0f}, 2.0f, {640.0f, 480.0f}, {7.0f, 3.0f}, perspective, 1.0f};
  v.pitch = genie::view_pitch::isometric;
  v.heading = genie::heading_for(direction, v.pitch);
  return v;
}
} // namespace

TEST(View2dIsometricTest, ACellIsADiamondTwiceAsWideAsHigh) {
  const view_2d v = isometric_view(genie::view_heading::north);
  const vec2 top = v.to_screen({100.0f, 50.0f}), right = v.to_screen({132.0f, 50.0f});
  const vec2 bottom = v.to_screen({132.0f, 82.0f}), left = v.to_screen({100.0f, 82.0f});
  EXPECT_NEAR(top.x, bottom.x, 1e-3f);
  EXPECT_NEAR(left.y, right.y, 1e-3f);
  EXPECT_GT(right.x, top.x); // +x runs down-right, +y down-left
  EXPECT_GT(right.y, top.y);
  EXPECT_LT(left.x, top.x);
  EXPECT_NEAR(right.x - left.x, 2.0f * (bottom.y - top.y), 1e-3f);
}

TEST(View2dIsometricTest, HeightsAreNotForeshortened) {
  const view_2d v = isometric_view(genie::view_heading::north);
  const vec2 ground{130.0f, 80.0f};
  const vec2 foot = v.to_screen_upright(ground, ground);
  const vec2 head = v.to_screen_upright(ground, {ground.x, ground.y - 32.0f});
  EXPECT_NEAR(foot.x, head.x, 1e-3f);
  EXPECT_NEAR(foot.y - head.y, 64.0f, 1e-3f);
}

TEST(View2dIsometricTest, EachDirectionTurnsTheMapAQuarter) {
  // World +x: down-right looking north, then up-right, up-left, down-left.
  const int signs[4][2] = {{1, 1}, {1, -1}, {-1, -1}, {-1, 1}};
  for (int i = 0; i < 4; ++i) {
    const view_2d v = isometric_view(kQuarters[i]);
    EXPECT_TRUE(genie::is_diagonal(v.heading));
    EXPECT_EQ(genie::quarter_heading(v.heading), kQuarters[i]);
    EXPECT_STREQ(genie::view_heading_name(v.heading), genie::view_heading_name(kQuarters[i]));
    const vec2 d = v.to_screen({110.0f, 50.0f}) - v.to_screen({100.0f, 50.0f});
    EXPECT_GT(d.x * static_cast<float>(signs[i][0]), 1.0f) << i;
    EXPECT_GT(d.y * static_cast<float>(signs[i][1]), 1.0f) << i;
    EXPECT_EQ(genie::turned_heading(v.heading, 1), genie::diagonal_heading(kQuarters[(i + 1) % 4]));
  }
}

TEST(View2dIsometricTest, ProjectionsInvert) {
  for (const float perspective : {0.0f, 0.35f})
    for (const auto direction : kQuarters) {
      view_2d v = isometric_view(direction, perspective);
      const vec2 ground{130.0f, 80.0f};
      const vec2 back = v.to_world(v.to_screen(ground));
      EXPECT_NEAR(back.x, ground.x, 1e-2f);
      EXPECT_NEAR(back.y, ground.y, 1e-2f);
      const vec2 turned = v.unturn(v.turn(ground));
      EXPECT_NEAR(turned.x, ground.x, 1e-3f);
      EXPECT_NEAR(turned.y, ground.y, 1e-3f);
      v.lift = 5.0f;
      for (const float z : {0.0f, 48.0f}) {
        const vec2 point{ground.x, ground.y - z};
        const auto floor = v.point_on_floor(v.to_screen_upright(ground, point), z);
        ASSERT_TRUE(floor.has_value());
        EXPECT_NEAR(floor->x, ground.x, 1e-2f);
        EXPECT_NEAR(floor->y, ground.y, 1e-2f);
        const vec2 card = v.to_world_upright(ground, v.to_screen_upright(ground, point));
        EXPECT_NEAR(card.x, point.x, 1e-2f);
        EXPECT_NEAR(card.y, point.y, 1e-2f);
      }
    }
}

TEST(View2dIsometricTest, GroundVectorUndoesTheForeshortening) {
  for (const auto direction : kQuarters) {
    const view_2d v = isometric_view(direction);
    const vec2 pixels{24.0f, -10.0f};
    const vec2 ground = v.ground_vector({pixels.x / v.zoom, pixels.y / v.zoom});
    const vec2 drawn = v.to_screen(v.camera + ground) - v.to_screen(v.camera);
    EXPECT_NEAR(drawn.x, pixels.x, 1e-3f);
    EXPECT_NEAR(drawn.y, pixels.y, 1e-3f);
  }
}

TEST(View2dIsometricTest, VisibleRectCoversTheScreen) {
  for (const float perspective : {0.0f, 0.35f})
    for (const auto direction : kQuarters) {
      const view_2d v = isometric_view(direction, perspective);
      const rect seen = v.visible_rect();
      for (const float x : {0.0f, 640.0f})
        for (const float y : {0.0f, 480.0f}) {
          const vec2 p = v.to_world(vec2{x, y} + v.origin);
          EXPECT_GE(p.x, seen.min.x - 0.1f);
          EXPECT_LE(p.x, seen.max.x + 0.1f);
          EXPECT_GE(p.y, seen.min.y - 0.1f);
          EXPECT_LE(p.y, seen.max.y + 0.1f);
        }
    }
}

TEST(View2dIsometricTest, TurnRectBoundsAllFourCorners) {
  const view_2d v = isometric_view(genie::view_heading::north);
  const rect r{{100.0f, 50.0f}, {132.0f, 82.0f}};
  const rect turned = v.turn_rect(r);
  for (const vec2 corner : {r.min, vec2{r.max.x, r.min.y}, r.max, vec2{r.min.x, r.max.y}}) {
    const vec2 p = v.turn(corner);
    EXPECT_GE(p.x, turned.min.x - 1e-3f);
    EXPECT_LE(p.x, turned.max.x + 1e-3f);
    EXPECT_GE(p.y, turned.min.y - 1e-3f);
    EXPECT_LE(p.y, turned.max.y + 1e-3f);
  }
}
