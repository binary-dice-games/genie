// MIT License © 2026 Binary Dice Games
/// @file test_shadow_projection.cpp
/// @brief Pure-math tests for spec/33_2d_shadows/DESIGN.md section 3.2.
#include "src/render/shadow_projection.hpp"

#include <gtest/gtest.h>

using namespace bdg::genie;
namespace sh = bdg::genie::shadow;

namespace {

sh::light_desc point_light(vec2 pos, float height) {
  sh::light_desc l;
  l.position = pos;
  l.height = height;
  l.max_length = 10000.0f;
  return l;
}

sh::light_desc sun(vec2 travel, float elevation_radians) {
  sh::light_desc l;
  l.directional = true;
  l.travel = travel;
  l.elevation = elevation_radians;
  l.max_length = 10000.0f;
  return l;
}

} // namespace

TEST(ShadowProjection, PointLightGroundLengthMatchesFormula) {
  // Light at (0, 0) height 100; caster base 50 units away along +x, height 20.
  auto l = point_light({0, 0}, 100.0f);
  auto top = sh::project_to_ground(l, {50, 0}, 0.0f, 20.0f);
  ASSERT_TRUE(top.valid);
  float expected_length = 50.0f * 20.0f / 100.0f; // d * H / Lz (a shear)
  EXPECT_NEAR(top.pos.x - 50.0f, expected_length, 1e-3f);
  EXPECT_NEAR(top.pos.y, 0.0f, 1e-3f);
  // The base of the card maps onto itself.
  auto foot = sh::project_to_ground(l, {50, 0}, 0.0f, 0.0f);
  EXPECT_NEAR(foot.pos.x, 50.0f, 1e-4f);
}

TEST(ShadowProjection, HigherPointLightGivesShorterShadow) {
  auto low = sh::project_to_ground(point_light({0, 0}, 40.0f), {60, 0}, 0.0f, 20.0f);
  auto high = sh::project_to_ground(point_light({0, 0}, 80.0f), {60, 0}, 0.0f, 20.0f);
  ASSERT_TRUE(low.valid && high.valid);
  float low_len = low.pos.x - 60.0f;
  float high_len = high.pos.x - 60.0f;
  EXPECT_GT(low_len, high_len);
  EXPECT_NEAR(low_len, 60.0f * 20.0f / 40.0f, 1e-3f);  // 30
  EXPECT_NEAR(high_len, 60.0f * 20.0f / 80.0f, 1e-3f); // 15
}

TEST(ShadowProjection, LightDirectlyAbovePointLightGivesNoDisplacement) {
  auto l = point_light({10, 10}, 100.0f);
  auto top = sh::project_to_ground(l, {10, 10}, 0.0f, 30.0f);
  ASSERT_TRUE(top.valid);
  EXPECT_NEAR(top.pos.x, 10.0f, 1e-3f);
  EXPECT_NEAR(top.pos.y, 10.0f, 1e-3f);
}

TEST(ShadowProjection, DirectionalLengthIsHeightOverTanElevation) {
  const float deg = 3.14159265f / 180.0f;
  auto l = sun({1, 0}, 30.0f * deg);
  auto top = sh::project_to_ground(l, {0, 0}, 0.0f, 10.0f);
  ASSERT_TRUE(top.valid);
  EXPECT_NEAR(top.pos.x, 10.0f / std::tan(30.0f * deg), 1e-3f);
  EXPECT_NEAR(top.pos.y, 0.0f, 1e-3f);
  // Higher sun, shorter shadow.
  auto high = sh::project_to_ground(sun({1, 0}, 60.0f * deg), {0, 0}, 0.0f, 10.0f);
  EXPECT_LT(high.pos.x, top.pos.x);
}

TEST(ShadowProjection, ShadowBaseStaysOnTheSpriteBase) {
  // Whatever the light direction, the bottom edge does not rotate.
  auto l = sun({0.6f, 0.8f}, 0.5f);
  auto left = sh::project_to_ground(l, {10, 20}, -5.0f, 0.0f);
  auto right = sh::project_to_ground(l, {10, 20}, 5.0f, 0.0f);
  EXPECT_NEAR(left.pos.x, 5.0f, 1e-4f);
  EXPECT_NEAR(right.pos.x, 15.0f, 1e-4f);
  EXPECT_NEAR(left.pos.y, 20.0f, 1e-4f);
  EXPECT_NEAR(right.pos.y, 20.0f, 1e-4f);
}

TEST(ShadowProjection, ShadowFadesAsTheLightBecomesParallelToTheSprite) {
  auto alpha = [](vec2 travel) { return sh::project_to_ground(sun(travel, 0.8f), {0, 0}, 0.0f, 10.0f).alpha; };
  EXPECT_NEAR(alpha({0, 1}), 1.0f, 1e-4f);
  EXPECT_NEAR(alpha({1, 0}), 0.0f, 1e-4f);
  const float grazing = alpha({0.9747f, 0.2236f});
  EXPECT_GT(grazing, 0.0f);
  EXPECT_LT(grazing, 1.0f);
}

TEST(ShadowProjection, FacingAxisIsStableDirectlyUnderThePointLight) {
  auto l = point_light({3, 4}, 50.0f);
  vec2 a = sh::light_facing_axis(l, {3, 4});
  EXPECT_NEAR(a.length(), 1.0f, 1e-5f);
}

TEST(ShadowProjection, LengthIsCappedAndFades) {
  auto l = sun({0, 1}, sh::kMinElevation); // grazing sun: effectively infinite
  l.max_length = 50.0f;
  auto top = sh::project_to_ground(l, {0, 0}, 0.0f, 10.0f);
  ASSERT_TRUE(top.valid);
  EXPECT_NEAR(top.pos.y, 50.0f, 1e-3f);
  EXPECT_NEAR(top.alpha, 0.0f, 1e-4f);
  // A short shadow is fully opaque.
  auto base = sh::project_to_ground(l, {0, 0}, 0.0f, 0.0f);
  EXPECT_NEAR(base.alpha, 1.0f, 1e-4f);
}

TEST(ShadowProjection, TallCardNearLowLightKeepsItsRowsApart) {
  // Card taller than the light, near it, with a short max length: rows must
  // stay ordered (no collapse onto one line) and finite.
  auto l = point_light({0, 0}, 20.0f);
  l.max_length = 60.0f;
  float prev = -1.0f;
  for (float z = 0.0f; z <= 60.0f; z += 5.0f) {
    auto p = sh::project_to_ground(l, {30, 0}, 0.0f, z);
    ASSERT_TRUE(p.valid);
    EXPECT_GT(p.pos.x, prev);
    EXPECT_LE(p.pos.x - 30.0f, 60.0f);
    prev = p.pos.x;
  }
}

TEST(ShadowProjection, PointLightRangeFadesShadowOut) {
  auto l = point_light({0, 0}, 100.0f);
  l.range = 100.0f;
  auto inside = sh::project_to_ground(l, {0, 10}, 0.0f, 10.0f);
  auto outside = sh::project_to_ground(l, {0, 95}, 0.0f, 10.0f);
  EXPECT_NEAR(inside.alpha, 1.0f, 1e-4f);
  EXPECT_LT(outside.alpha, 0.5f);
  EXPECT_TRUE(sh::in_reach(l, {10, 0}, 0.0f));
  EXPECT_FALSE(sh::in_reach(l, {150, 0}, 10.0f));
  EXPECT_TRUE(sh::in_reach(sun({1, 0}, 0.5f), {1e6f, 0}, 0.0f));
}

TEST(ShadowProjection, CardPlaneProjectionRequiresCasterBetweenLightAndPlane) {
  // Point light at y = 0 (height 100). Receiver plane at y = 100.
  auto l = point_light({0, 0}, 100.0f);
  // Caster at y = 50 is between light and plane: valid.
  auto between = sh::project_to_card_plane(l, {0, 50}, 0.0f, 20.0f, 100.0f);
  EXPECT_TRUE(between.valid);
  // Caster at y = 150 is beyond the plane (lambda < 0): no shadow on it.
  auto beyond = sh::project_to_card_plane(l, {0, 150}, 0.0f, 20.0f, 100.0f);
  EXPECT_FALSE(beyond.valid);
}

TEST(ShadowProjection, CardPlaneShadowLandsLowerOnTheReceiver) {
  // Light (0,0,100), caster at y=50 height 20, plane y=60.
  auto l = point_light({0, 0}, 100.0f);
  auto p = sh::project_to_card_plane(l, {0, 50}, 5.0f, 20.0f, 60.0f);
  ASSERT_TRUE(p.valid);
  // travel = 10, cot = 50/100: the ray drops 20, z' = 0; x keeps u.
  EXPECT_NEAR(p.pos.x, 5.0f, 1e-3f);
  EXPECT_NEAR(p.pos.y, 0.0f, 1e-3f);
}

TEST(ShadowProjection, DirectionalCardPlaneDropsLightParallelToPlane) {
  auto l = sun({1, 0}, 0.5f); // travels along x: parallel to y-planes
  EXPECT_FALSE(sh::project_to_card_plane(l, {0, 0}, 0.0f, 10.0f, 40.0f).valid);
  auto l2 = sun({0, 1}, 0.5f);
  EXPECT_TRUE(sh::project_to_card_plane(l2, {0, 0}, 0.0f, 10.0f, 40.0f).valid);
  // Light travelling toward -y never reaches a plane at larger y.
  auto l3 = sun({0, -1}, 0.5f);
  EXPECT_FALSE(sh::project_to_card_plane(l3, {0, 0}, 0.0f, 10.0f, 40.0f).valid);
}

TEST(ShadowProjection, StripCountAndBounds) {
  EXPECT_EQ(sh::strip_count(sun({1, 0}, 0.5f), 30.0f, true), 1);
  int low = sh::strip_count(point_light({0, 0}, 100.0f), 5.0f, true);
  int tall = sh::strip_count(point_light({0, 0}, 100.0f), 90.0f, true);
  EXPECT_GE(low, 4);
  EXPECT_LE(tall, 16);
  EXPECT_GT(tall, low);

  auto l = point_light({0, 0}, 50.0f);
  l.max_length = 100.0f;
  rect b = sh::shadow_bounds(l, {10, 20}, 8.0f, 30.0f);
  EXPECT_FLOAT_EQ(b.min.x, 10.0f - 108.0f);
  EXPECT_FLOAT_EQ(b.max.y, 20.0f + 108.0f);
  EXPECT_FLOAT_EQ(b.min.y, 20.0f - 30.0f - 108.0f);
}

TEST(ShadowProjection, CardAlongTheYAxisCastsSideways) {
  // A wall on the line x = 50, lit from the west: its shadow goes east.
  auto l = sun({1.0f, 0.0f}, 0.7853982f);
  const vec2 axis{0.0f, 1.0f};
  auto foot = sh::project_to_ground(l, {50, 0}, -10.0f, 0.0f, axis);
  EXPECT_NEAR(foot.pos.x, 50.0f, 1e-3f);
  EXPECT_NEAR(foot.pos.y, -10.0f, 1e-3f);
  auto top = sh::project_to_ground(l, {50, 0}, -10.0f, 20.0f, axis);
  EXPECT_NEAR(top.pos.x, 70.0f, 1e-2f);
  EXPECT_NEAR(top.pos.y, -10.0f, 1e-3f);
  EXPECT_NEAR(top.alpha, 1.0f, 1e-3f); // across the card, not along it
  // Along the card it fades out instead.
  EXPECT_NEAR(sh::project_to_ground(sun({0.0f, 1.0f}, 0.7853982f), {50, 0}, 0.0f, 20.0f, axis).alpha, 0.0f, 1e-3f);
}

// ── A footprint's line (spec/75_buildings section 4.7) ───────────────────────

TEST(ShadowProjection, AFootprintsLineRunsBetweenTheCornersTheLightSeesOutermost) {
  // The diamond an isometric view makes of a square.
  const std::array<vec2, 4> diamond{{{0, -10}, {10, 0}, {0, 10}, {-10, 0}}};
  for (const float y : {-1.0f, 1.0f}) { // from either side, left stays left
    const sh::footprint_line line(diamond, {0, y});
    EXPECT_NEAR(line.at(0).x, -10, 1e-4f);
    EXPECT_NEAR(line.at(1).x, 10, 1e-4f);
    for (const float share : {0.0f, 0.3f, 0.5f, 1.0f})
      EXPECT_NEAR(line.at(share).y, 0, 1e-4f) << share;
  }
  // A light from the side sees it from the near to the far corner.
  const sh::footprint_line side(diamond, {1, 0});
  EXPECT_NEAR(std::fabs(side.at(0).y - side.at(1).y), 20, 1e-4f);
}

TEST(ShadowProjection, AFootprintsLineStaysInItAndDoesNotJumpAsTheLightTurns) {
  const std::array<vec2, 4> box{{{-15, -10}, {15, -10}, {15, 10}, {-15, 10}}};
  sh::footprint_line before(box, {0, 1});
  for (float angle = 0.01f; angle < 1.56f; angle += 0.01f) {
    const vec2 a{std::sin(angle), std::cos(angle)}, across{a.y, -a.x};
    const sh::footprint_line line(box, a);
    for (const float share : {0.0f, 0.1f, 0.5f, 0.8f, 1.0f}) {
      const vec2 p = line.at(share);
      EXPECT_LT((p - before.at(share)).length(), 2.0f) << angle << " " << share;
      EXPECT_LT(std::fabs(p.x), 17.0f) << angle << " " << share;
      EXPECT_LT(std::fabs(p.y), 12.0f) << angle << " " << share;
    }
    const float width = 2.0f * (15 * std::fabs(across.x) + 10 * std::fabs(across.y));
    EXPECT_NEAR((line.at(1) - line.at(0)).dot(across), width, 1e-3f) << angle;
    before = line;
  }
}
