// MIT License © 2026 Binary Dice Games
/// @file test_light_gizmo.cpp
/// @brief The handle math of the light gizmos (src/imgui/light_gizmo.hpp).
#include <gtest/gtest.h>

#include "src/imgui/light_gizmo.hpp"

#include <cmath>

using bdg::genie::drag_spot_part;
using bdg::genie::drag_sun_elevation;
using bdg::genie::light_part;
using bdg::genie::spot_handle_world;
using bdg::genie::spot_shape;
using bdg::genie::sun_aim_turn;
using bdg::genie::sun_aim_world;
using bdg::genie::sun_elevation_world;
using bdg::genie::sun_shape;
using bdg::genie::vec2;

namespace {

constexpr float kPi = 3.14159265358979f;

spot_shape cone() {
  spot_shape s;
  s.center = {100.0f, 100.0f};
  s.forward = {0.0f, -1.0f};
  s.outer_radius = 200.0f;
  s.inner_radius = 50.0f;
  s.outer_angle = 90.0f;
  s.inner_angle = 40.0f;
  return s;
}

} // namespace

// ── Point / spot light ──────────────────────────────────────────────────────

TEST(LightGizmo, RadiusHandlesSitOnTheForwardAxis) {
  const spot_shape s = cone();
  const vec2 outer = spot_handle_world(s, light_part::outer_radius, 0.0f);
  const vec2 inner = spot_handle_world(s, light_part::inner_radius, 0.0f);
  EXPECT_NEAR(outer.x, 100.0f, 1e-3f);
  EXPECT_NEAR(outer.y, -100.0f, 1e-3f);
  EXPECT_NEAR(inner.y, 50.0f, 1e-3f);
}

TEST(LightGizmo, ZeroInnerRadiusHandleKeepsAMinimumOffset) {
  spot_shape s = cone();
  s.inner_radius = 0.0f;
  const vec2 inner = spot_handle_world(s, light_part::inner_radius, 14.0f);
  EXPECT_NEAR((inner - s.center).length(), 14.0f, 1e-3f);
}

TEST(LightGizmo, AngleHandlesSitOnTheHalfAngleEdge) {
  const spot_shape s = cone();
  const vec2 outer = spot_handle_world(s, light_part::outer_angle, 0.0f);
  EXPECT_NEAR((outer - s.center).length(), 200.0f, 1e-2f);
  EXPECT_NEAR(std::abs(bdg::genie::signed_angle(s.forward, outer - s.center)), 45.0f * kPi / 180.0f, 1e-4f);
  const vec2 inner = spot_handle_world(s, light_part::inner_angle, 0.0f);
  EXPECT_NEAR((inner - s.center).length(), 125.0f, 1e-2f); // halfway between the radii
  EXPECT_NEAR(std::abs(bdg::genie::signed_angle(s.forward, inner - s.center)), 20.0f * kPi / 180.0f, 1e-4f);
}

TEST(LightGizmo, DraggingTheOuterRadiusFollowsTheMouseDistance) {
  const spot_shape s = cone();
  const vec2 grab = spot_handle_world(s, light_part::outer_radius, 0.0f);
  const spot_shape out = drag_spot_part(s, light_part::outer_radius, grab, grab + vec2{0.0f, -60.0f}, false);
  EXPECT_NEAR(out.outer_radius, 260.0f, 1e-3f);
  EXPECT_FLOAT_EQ(out.inner_radius, 50.0f);
}

TEST(LightGizmo, ShrinkingTheOuterRadiusPullsTheInnerOneAlong) {
  const spot_shape s = cone();
  const vec2 grab = spot_handle_world(s, light_part::outer_radius, 0.0f);
  const spot_shape out = drag_spot_part(s, light_part::outer_radius, grab, s.center + vec2{0.0f, -20.0f}, false);
  EXPECT_NEAR(out.outer_radius, 20.0f, 1e-3f);
  EXPECT_FLOAT_EQ(out.inner_radius, 20.0f);
}

TEST(LightGizmo, TheInnerRadiusStaysWithinZeroAndTheOuterRadius) {
  const spot_shape s = cone();
  const vec2 grab = spot_handle_world(s, light_part::inner_radius, 0.0f);
  EXPECT_FLOAT_EQ(drag_spot_part(s, light_part::inner_radius, grab, grab + vec2{0.0f, -900.0f}, false).inner_radius,
      200.0f);
  EXPECT_FLOAT_EQ(drag_spot_part(s, light_part::inner_radius, grab, s.center, false).inner_radius, 0.0f);
}

TEST(LightGizmo, DraggingAnAngleHandleSetsTheFullOpening) {
  const spot_shape s = cone();
  const vec2 grab = spot_handle_world(s, light_part::outer_angle, 0.0f);
  // The mouse 60 degrees off the forward direction: a 120 degree cone.
  const vec2 mouse = s.center + vec2{std::sin(60.0f * kPi / 180.0f), -std::cos(60.0f * kPi / 180.0f)} * 150.0f;
  const spot_shape out = drag_spot_part(s, light_part::outer_angle, grab, mouse, false);
  EXPECT_NEAR(out.outer_angle, 120.0f, 1e-2f);
  EXPECT_FLOAT_EQ(out.inner_angle, 40.0f);
}

TEST(LightGizmo, TheInnerAngleNeverExceedsTheOuterAngle) {
  const spot_shape s = cone();
  const vec2 grab = spot_handle_world(s, light_part::inner_angle, 0.0f);
  // Mouse straight behind the light: 180 degrees from forward = 360 opening.
  const spot_shape out = drag_spot_part(s, light_part::inner_angle, grab, s.center + vec2{0.0f, 80.0f}, false);
  EXPECT_FLOAT_EQ(out.inner_angle, 90.0f);
  // Shrinking the outer angle below the inner one pulls it along.
  const spot_shape narrow = drag_spot_part(s, light_part::outer_angle, spot_handle_world(s, light_part::outer_angle, 0.0f),
      s.center + vec2{std::sin(10.0f * kPi / 180.0f), -std::cos(10.0f * kPi / 180.0f)} * 100.0f, false);
  EXPECT_NEAR(narrow.outer_angle, 20.0f, 1e-2f);
  EXPECT_NEAR(narrow.inner_angle, 20.0f, 1e-2f);
}

TEST(LightGizmo, SnapRoundsRadiiToTenAndAnglesToFive) {
  const spot_shape s = cone();
  const vec2 grab = spot_handle_world(s, light_part::outer_radius, 0.0f);
  EXPECT_FLOAT_EQ(drag_spot_part(s, light_part::outer_radius, grab, grab + vec2{0.0f, -13.0f}, true).outer_radius, 210.0f);
  const vec2 angle_grab = spot_handle_world(s, light_part::outer_angle, 0.0f);
  const vec2 mouse = s.center + vec2{std::sin(31.0f * kPi / 180.0f), -std::cos(31.0f * kPi / 180.0f)} * 100.0f;
  EXPECT_FLOAT_EQ(drag_spot_part(s, light_part::outer_angle, angle_grab, mouse, true).outer_angle, 60.0f);
}

// ── Directional light ───────────────────────────────────────────────────────

TEST(LightGizmo, SunHandlesStartOnTheTravelDirection) {
  sun_shape sun;
  sun.origin = {10.0f, 20.0f};
  sun.forward = {1.0f, 0.0f};
  sun.elevation = 0.0f;
  EXPECT_NEAR(sun_aim_world(sun, 80.0f).x, 90.0f, 1e-4f);
  EXPECT_NEAR(sun_elevation_world(sun, 50.0f).x, 60.0f, 1e-4f);
  EXPECT_NEAR(sun_elevation_world(sun, 50.0f).y, 20.0f, 1e-4f);
}

TEST(LightGizmo, SunElevationHandleSweepsAQuarterTurnToThePlusSide) {
  sun_shape sun;
  sun.forward = {1.0f, 0.0f};
  sun.elevation = 90.0f;
  const vec2 top = sun_elevation_world(sun, 50.0f);
  EXPECT_NEAR(top.x, 0.0f, 1e-3f);
  EXPECT_NEAR(top.y, 50.0f, 1e-3f);
}

TEST(LightGizmo, DraggingTheSunElevationClampsToZeroAndNinety) {
  sun_shape sun;
  sun.forward = {1.0f, 0.0f};
  EXPECT_NEAR(drag_sun_elevation(sun, {100.0f, 100.0f}, false), 45.0f, 1e-3f);
  EXPECT_FLOAT_EQ(drag_sun_elevation(sun, {-100.0f, 10.0f}, false), 90.0f);
  EXPECT_FLOAT_EQ(drag_sun_elevation(sun, {100.0f, -100.0f}, false), 0.0f);
  EXPECT_FLOAT_EQ(drag_sun_elevation(sun, {100.0f, 50.0f}, true), 25.0f);
}

TEST(LightGizmo, SunAimTurnIsTheAngleTheMouseSweptAroundTheOrigin) {
  EXPECT_NEAR(sun_aim_turn({0.0f, 0.0f}, {10.0f, 0.0f}, {0.0f, 10.0f}), kPi * 0.5f, 1e-5f);
  EXPECT_NEAR(sun_aim_turn({5.0f, 5.0f}, {15.0f, 5.0f}, {5.0f, -5.0f}), -kPi * 0.5f, 1e-5f);
  EXPECT_FLOAT_EQ(sun_aim_turn({5.0f, 5.0f}, {5.0f, 5.0f}, {9.0f, 9.0f}), 0.0f);
}
