// MIT License © 2026 Binary Dice Games
/// @file test_particle_shapes.cpp
/// @brief Particles are born in, blown in and drawn to shapes
///        (spec/73_particle_shapes/DESIGN.md section 3).
#include "src/particle/tests/particle_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bdg::genie::test {
namespace {

using ParticleShapesTest = particle_scene_test;

const std::vector<float> kPolygon{-40.0f, -20.0f, 40.0f, -20.0f, 40.0f, 30.0f, 0.0f, 0.0f, -40.0f, 30.0f};

TEST_F(ParticleShapesTest, EveryKindFillsItsAreaOrFollowsItsEdge) {
  for (const char* kind : {"Box", "Circle", "Line", "Polygon", "Spline"})
    for (const char* from : {"Area", "Edge"}) {
      SCOPED_TRACE(std::string{kind} + " " + from);
      auto& e = burst({300.0f, -70.0f, 0.0f}, 200,
          {{"shape", bison::key_t{kind}}, {"emit_from", bison::key_t{from}}, {"offset", floats{5.0f, 0.0f}},
              {"width", 80.0f}, {"height", 40.0f}, {"radius", 30.0f}, {"points", kPolygon},
              {"closed", std::string{kind} == "Spline"}});
      auto* pose = last_->pose();
      pose->set_rotation(0.6f);
      pose->set_scale(-2.0f, 1.5f);
      step();
      const auto born = live();
      ASSERT_EQ(born.size(), 200u);
      const transform2d back = last_->world_transform().inverse();
      int inner = 0;
      for (const auto& p : born) {
        const vec2 local = back.apply(p.world_position);
        const float to_edge = (e.shape().closest(local).point - local).length();
        if (std::string{kind} != "Line" && to_edge > 0.05f) {
          EXPECT_TRUE(e.shape().contains(local));
          ++inner;
        } else {
          EXPECT_LT(to_edge, 0.05f);
        }
      }
      const bool fills = std::string{from} == "Area" && std::string{kind} != "Line";
      if (fills)
        EXPECT_GT(inner, 150);
      else
        EXPECT_EQ(inner, 0);
    }
}

TEST_F(ParticleShapesTest, OutwardLeavesTheShapeAndNegativeSpeedEntersIt) {
  for (const float speed : {50.0f, -50.0f}) {
    burst({0.0f, 0.0f, 0.0f}, 60,
        {{"shape", "Circle"_key}, {"radius", 30.0f}, {"emit_from", "Edge"_key}, {"emit_direction", "Outward"_key},
            {"initial_speed", floats{speed, speed}}});
    step(0.2f);
    for (const auto& p : live())
      EXPECT_NEAR(p.world_position.length(), speed > 0.0f ? 40.0f : 20.0f, 0.1f);
  }
}

TEST_F(ParticleShapesTest, OutwardOfALineIsToItsRightAlsoWhenMirrored) {
  burst({0.0f, 0.0f, 0.0f}, 5,
      {{"shape", "Line"_key}, {"points", floats{-50.0f, 0.0f, 50.0f, 0.0f}}, {"emit_direction", "Outward"_key},
          {"initial_speed", floats{10.0f, 10.0f}}});
  step(1.0f);
  const float right = live().at(0).world_position.y;
  EXPECT_NEAR(std::abs(right), 10.0f, 1e-3f);
  // Mirrored left to right the line runs the other way, its normal stays.
  burst({0.0f, 0.0f, 0.0f}, 5,
      {{"shape", "Line"_key}, {"points", floats{-50.0f, 0.0f, 50.0f, 0.0f}}, {"emit_direction", "Outward"_key},
          {"initial_speed", floats{10.0f, 10.0f}}});
  last_->pose()->set_scale(-1.0f, 1.0f);
  step(1.0f);
  EXPECT_NEAR(live().at(0).world_position.y, right, 1e-3f);
}

TEST_F(ParticleShapesTest, SpreadTurnsTheOutwardDirection) {
  burst({0.0f, 0.0f, 0.0f}, 200,
      {{"shape", "Circle"_key}, {"radius", 30.0f}, {"emit_from", "Edge"_key}, {"emit_direction", "Outward"_key},
          {"initial_direction_spread_degrees", 60.0f}, {"initial_speed", floats{10.0f, 10.0f}}});
  step();
  float widest = 0.0f;
  for (const auto& p : live()) {
    const vec2 n = p.world_position.normalized();
    const float off = std::acos(std::clamp(n.dot(p.heading), -1.0f, 1.0f)) * 180.0f / std::numbers::pi_v<float>;
    EXPECT_LE(off, 30.1f);
    widest = std::max(widest, off);
  }
  EXPECT_GT(widest, 20.0f);
}

TEST_F(ParticleShapesTest, WindBlowsOnlyInsideItsArea) {
  wind({0.0f, 0.0f, 0.0f}, {{"shape", "Box"_key}, {"width", 100.0f}, {"height", 100.0f}, {"strength", 100.0f}});
  // Flies through from the left: unmoved before, faster inside, steady after.
  burst({-150.0f, 0.0f, 0.0f}, 1, {{"initial_speed", floats{200.0f, 200.0f}}, {"life", floats{9.0f, 9.0f}}});
  const auto speed_now = [&] {
    const float x = live().at(0).world_position.x;
    step(0.01f);
    return (live().at(0).world_position.x - x) / 0.01f;
  };
  step(0.01f);
  EXPECT_NEAR(speed_now(), 200.0f, 0.5f);
  step(0.01f, 60);
  EXPECT_GT(speed_now(), 205.0f);
  step(0.01f, 120);
  const float after = speed_now();
  step(0.01f, 20);
  EXPECT_NEAR(speed_now(), after, 0.5f);
}

TEST_F(ParticleShapesTest, FalloffWeakensTheWindTowardTheEdge) {
  wind({0.0f, 0.0f, 0.0f},
      {{"shape", "Circle"_key}, {"radius", 100.0f}, {"strength", 100.0f}, {"falloff", 50.0f}});
  std::vector<float> moved;
  for (const float y : {0.0f, 60.0f, 75.0f, 90.0f, 110.0f}) {
    burst({0.0f, y, 0.0f}, 1, {});
    step(0.1f);
    moved.push_back(live().at(0).world_position.x);
  }
  EXPECT_NEAR(moved[0], 1.0f, 1e-3f); // a * dt * dt
  EXPECT_NEAR(moved[1], 0.8f, 1e-2f);
  EXPECT_NEAR(moved[2], 0.5f, 1e-2f);
  EXPECT_NEAR(moved[3], 0.2f, 1e-2f);
  EXPECT_EQ(moved[4], 0.0f);
}

TEST_F(ParticleShapesTest, AreasAddUpAndOneScaledToNothingIsNowhere) {
  wind({0.0f, 0.0f, 0.0f}, {{"shape", "Box"_key}, {"strength", 100.0f}});
  wind({0.0f, 0.0f, 0.0f}, {{"strength", 100.0f}});
  wind({0.0f, 0.0f, 0.0f}, {{"shape", "Box"_key}, {"strength", 1000.0f}});
  last_->pose()->set_scale(0.0f, 0.0f);
  burst({0.0f, 0.0f, 0.0f}, 1, {});
  step(0.1f);
  EXPECT_NEAR(live().at(0).world_position.x, 2.0f, 1e-3f);
}

TEST_F(ParticleShapesTest, ALocalDirectionTurnsWithTheObject) {
  for (const bool local : {false, true}) {
    wind({0.0f, 0.0f, 0.0f},
        {{"shape", "Box"_key}, {"strength", 100.0f}, {"direction_space", local ? "Local"_key : "World"_key}});
    last_->pose()->set_rotation(std::numbers::pi_v<float> * 0.5f);
  }
  burst({0.0f, 0.0f, 0.0f}, 1, {});
  step(0.1f);
  EXPECT_NEAR(live().at(0).world_position.x, 1.0f, 1e-3f);
  EXPECT_NEAR(live()[0].world_position.y, 1.0f, 1e-3f);
}

TEST_F(ParticleShapesTest, AreasAndAttractorsStayInTheirSpaceGlobalWindDoesNot) {
  auto hud = add_layer("Hud", true);
  auto far = add_layer("Far");
  const auto x_after = [&](std::shared_ptr<layer> lyr) {
    burst({0.0f, 0.0f, 0.0f}, 1, {}, std::move(lyr));
    step(0.1f);
    return live().at(0).world_position.x;
  };
  attractor({50.0f, 0.0f, 0.0f}, {});
  wind({0.0f, 0.0f, 0.0f}, {{"shape", "Box"_key}});
  EXPECT_GT(x_after(world_), 0.0f);
  EXPECT_GT(x_after(far), 0.0f);
  EXPECT_EQ(x_after(hud), 0.0f);
  wind({0.0f, 0.0f, 0.0f}, {{"strength", 100.0f}});
  EXPECT_NEAR(x_after(hud), 1.0f, 1e-3f);
  // And the other way round.
  attractor({-50.0f, 0.0f, 0.0f}, {{"strength", 9000.0f}}, hud);
  EXPECT_LT(x_after(hud), 0.0f);
  EXPECT_GT(x_after(world_), 0.0f);
}

TEST_F(ParticleShapesTest, ParticlesAreDrawnToTheNearestPointOfTheOutline) {
  struct test_case {
    const char* kind;
    vec2 from, way;
  };
  for (const test_case& c : {test_case{"Circle", {10.0f, 0.0f}, {1.0f, 0.0f}}, // from inside out to the ring
           test_case{"Circle", {0.0f, 90.0f}, {0.0f, -1.0f}}, test_case{"Box", {30.0f, 5.0f}, {1.0f, 0.0f}},
           test_case{"Point", {0.0f, 30.0f}, {0.0f, -1.0f}}, test_case{"Line", {20.0f, 30.0f}, {0.0f, -1.0f}}}) {
    SCOPED_TRACE(c.kind);
    SetUp();
    attractor({0.0f, 0.0f, 0.0f},
        {{"shape", bison::key_t{c.kind}}, {"radius", 50.0f}, {"width", 100.0f}, {"height", 100.0f},
            {"points", floats{-50.0f, 0.0f, 50.0f, 0.0f}}});
    burst({c.from.x, c.from.y, 0.0f}, 1, {});
    step(0.1f);
    const vec2 moved = (live().at(0).world_position - c.from).normalized();
    EXPECT_NEAR(moved.x, c.way.x, 0.01f);
    EXPECT_NEAR(moved.y, c.way.y, 0.01f);
  }
}

TEST_F(ParticleShapesTest, AnOldLineOfSomeLengthPullsAsBeforeWhateverItsScale) {
  auto& line = attractor({0.0f, 0.0f, 0.0f}, {{"shape", "Line"_key}, {"length", 80.0f}});
  last_->pose()->set_scale(4.0f, 4.0f);
  burst({60.0f, 20.0f, 0.0f}, 1, {});
  step(0.1f);
  EXPECT_NEAR(live().at(0).world_position.x, 60.0f, 1e-3f); // the line passes above it
  burst({100.0f, 0.0f, 0.0f}, 1, {});
  step(0.1f);
  EXPECT_LT(live().at(0).world_position.x, 100.0f); // it ended at 80
  // Points, once there are any, are the line.
  line["points"_key] = floats{0.0f, 0.0f, 100.0f, 0.0f};
  burst({200.0f, 20.0f, 0.0f}, 1, {});
  step(0.1f);
  EXPECT_NEAR(live().at(0).world_position.x, 200.0f, 1e-3f);
}

} // namespace
} // namespace bdg::genie::test
