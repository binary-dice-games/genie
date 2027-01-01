// MIT License © 2026 Binary Dice Games
/// @file test_particle_plane.cpp
/// @brief Particles of vertical-plane scenes live in the physics plane
///        (spec/73_particle_shapes/DESIGN.md section 4).
#include "src/particle/tests/particle_fixture.hpp"

#include "src/scene/rigidbody_component.hpp"

namespace bdg::genie::test {
namespace {

class ParticlePlaneTest : public particle_scene_test {
 protected:
  void SetUp() override {
    particle_scene_test::SetUp();
    (*scene_)["physics_plane"_key] = "Vertical"_key;
  }
};

TEST_F(ParticlePlaneTest, UprightParticlesAreAtTheirHeight) {
  burst({10.0f, 64.0f, 30.0f}, 1, {});
  step();
  ASSERT_EQ(count(), 1u);
  EXPECT_EQ(live()[0].world_position, (vec2{10.0f, -30.0f}));
  // Flat on the ground, or on a screen-space layer, they use x and y.
  burst({10.0f, 64.0f, 30.0f}, 1, {{"ground_orientation", "Flat"_key}});
  step();
  EXPECT_EQ(live().at(0).world_position, (vec2{10.0f, 64.0f}));
  burst({10.0f, 64.0f, 30.0f}, 1, {}, add_layer("Hud", true));
  step();
  EXPECT_EQ(live().at(0).world_position, (vec2{10.0f, 64.0f}));
}

TEST_F(ParticlePlaneTest, AnAttractorActsByHeightAndIgnoresItsRow) {
  burst({0.0f, 0.0f, 0.0f}, 1, {});
  attractor({0.0f, 500.0f, 50.0f}, {{"falloff_radius", 100.0f}});
  step(0.1f);
  const vec2 up = live().at(0).world_position;
  EXPECT_NEAR(up.x, 0.0f, 1e-4f);
  EXPECT_LT(up.y, 0.0f); // above
}

TEST_F(ParticlePlaneTest, AnAttractorAtTheSameHeightPullsSideways) {
  burst({0.0f, 32.0f, 20.0f}, 1, {});
  attractor({40.0f, 96.0f, 20.0f}, {{"falloff_radius", 100.0f}});
  step(0.1f);
  EXPECT_GT(live().at(0).world_position.x, 0.0f);
  EXPECT_NEAR(live()[0].world_position.y, -20.0f, 1e-4f);
}

TEST_F(ParticlePlaneTest, AWindAreaIsWhereItStands) {
  wind({0.0f, 0.0f, 100.0f},
      {{"shape", "Box"_key}, {"width", 40.0f}, {"height", 40.0f}, {"direction", floats{0.0f, -1.0f}}});
  burst({0.0f, 300.0f, 100.0f}, 1, {});
  const auto inside = id_;
  burst({0.0f, 0.0f, 0.0f}, 1, {});
  step(0.1f);
  EXPECT_LT(live(inside).at(0).world_position.y, -100.0f);
  EXPECT_EQ(live().at(0).world_position.y, 0.0f);
}

TEST_F(ParticlePlaneTest, AParticleBouncesOffTheFloorBelow) {
  add<rigidbody_component>({0.0f, 0.0f, -20.0f}, "RigidbodyComponent"_key,
      {{"body_type", "Static"_key}, {"shape", "Box"_key}, {"width", 200.0f}, {"height", 20.0f}});
  burst({0.0f, 0.0f, 40.0f}, 1,
      {{"collide_with_geometry", true}, {"collision_bounce", 1.0f}, {"gravity", floats{0.0f, 400.0f}},
          {"life", floats{9.0f, 9.0f}}, {"size", floats{4.0f, 4.0f}}});
  float lowest = -1e9f;
  for (int i = 0; i < 60; ++i) {
    physics_->debug_step(*scene_, 1.0f / 60.0f);
    step(1.0f / 60.0f);
    lowest = std::max(lowest, live().at(0).world_position.y);
  }
  EXPECT_GT(lowest, 0.0f);  // it fell
  EXPECT_LT(lowest, 20.0f); // not through the floor, whose top is at y = 10
}

TEST_F(ParticlePlaneTest, BoundsAreByHeight) {
  // Born 200 deep, 30 high: inside (x, -height) bounds that end at 100.
  const floats bounds{-100.0f, -100.0f, 100.0f, 0.0f};
  burst({0.0f, 200.0f, 30.0f}, 1, {{"bounds", bounds}});
  step(0.01f);
  EXPECT_EQ(count(), 1u);
  burst({0.0f, 0.0f, 130.0f}, 1, {{"bounds", bounds}});
  step(0.01f);
  EXPECT_EQ(count(), 0u);
}

} // namespace
} // namespace bdg::genie::test
