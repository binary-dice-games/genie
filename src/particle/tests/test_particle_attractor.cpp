// MIT License © 2026 Binary Dice Games
// Tests for genie::particle_attractor_component / particle_force_field_component
// (milestone (d)). Uses debug_step() for every deterministic behavioral
// assertion, mirroring test_particle_manager.cpp's fixture shape. Every
// test isolates the force under test by zeroing out everything else that
// could move a particle (initial_speed=0, no direction spread), the same
// "zero out everything except what's under test" pattern
// test_particle_manager.cpp's variance tests already use.
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/vec2.hpp"
#include "src/particle/particle_attractor_component.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_force_field_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

struct ParticleAttractorTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr assets;
  genie::event_manager_ptr events;
  genie::particle_manager_ptr particle_mgr;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
    auto resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
    events = genie::event_manager::instantiate();
    particle_mgr = genie::particle_manager::instantiate(events, assets, nullptr);
  }

  static std::pair<genie::scene_ptr, std::shared_ptr<genie::layer>> make_scene() {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    return {sc, lyr};
  }

  // Attaches a PoseComponent set to (x, y) so the object's world position
  // (and therefore an attached emitter's spawn point, or an attractor's own
  // point/line origin) is something other than the default (0, 0).
  static void set_position(genie::object& obj, float x, float y) {
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    obj.set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    pose->set_position(x, y);
  }

  // initial_speed defaults to {0,0} (spread also defaults to 0 -- see
  // particle_emitter_component's own field default) so a spawned particle
  // starts perfectly at rest, moved only by whatever attractor/wind force
  // the test under way is exercising.
  std::shared_ptr<genie::particle_emitter_component> add_emitter(
      genie::object& obj, float spawn_rate, float life = 5.0f) {
    auto comp = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
    (*comp)["spawn_rate"_key] = spawn_rate;
    genie::vec2_field_view life_view((*comp)["life"_key]);
    life_view = genie::vec2{life, life};
    obj.set_component("ParticleEmitterComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
    return comp;
  }

  std::shared_ptr<genie::particle_attractor_component> add_attractor(
      genie::object& obj, bdg::bison::key_t shape, float strength, float falloff_radius, float length = 200.0f) {
    auto comp =
        dynamic::instantiate<genie::particle_attractor_component>("genie"_key, "ParticleAttractorComponent"_key);
    (*comp)["shape"_key] = shape;
    (*comp)["strength"_key] = strength;
    (*comp)["falloff_radius"_key] = falloff_radius;
    (*comp)["length"_key] = length;
    obj.set_component("ParticleAttractorComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
    return comp;
  }

  std::shared_ptr<genie::particle_force_field_component> add_wind(
      genie::object& obj, genie::vec2 direction, float strength, float turbulence = 0.0f) {
    auto comp = dynamic::instantiate<genie::particle_force_field_component>(
        "genie"_key, "ParticleForceFieldComponent"_key);
    genie::vec2_field_view dir_view((*comp)["direction"_key]);
    dir_view = direction;
    (*comp)["strength"_key] = strength;
    (*comp)["turbulence"_key] = turbulence;
    obj.set_component("ParticleForceFieldComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
    return comp;
  }

  static std::vector<genie::particle_manager::particle_draw_info> live_particles(
      genie::particle_manager& mgr, bdg::bison::key_t id) {
    std::vector<genie::particle_manager::particle_draw_info> out;
    mgr.for_each_live_particle(id, [&](const genie::particle_manager::particle_draw_info& p) { out.push_back(p); });
    return out;
  }
};

} // namespace

TEST_F(ParticleAttractorTest, PointAttractorPullsParticleToward) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  add_emitter(*emitter_obj, /*spawn_rate=*/1000.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  auto attractor_obj = genie::object::create("Attractor");
  set_position(*attractor_obj, 100.0f, 0.0f);
  add_attractor(*attractor_obj, "Point"_key, /*strength=*/1000.0f, /*falloff_radius=*/200.0f);
  lyr->add_object("Attractor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(attractor_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f); // Spawns one particle at (0,0), at rest.
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  float x1 = live_particles(*particle_mgr, id)[0].world_position.x;
  EXPECT_GT(x1, 0.0f); // Pulled toward the attractor at x=100.

  particle_mgr->debug_step(*sc, 0.05f);
  float x2 = live_particles(*particle_mgr, id)[0].world_position.x;
  EXPECT_GT(x2, x1); // Kept moving toward the attractor.
  EXPECT_LT(x2, 100.0f); // Hasn't overshot.
}

TEST_F(ParticleAttractorTest, NegativeStrengthRepelsParticle) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  add_emitter(*emitter_obj, /*spawn_rate=*/1000.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  auto attractor_obj = genie::object::create("Attractor");
  set_position(*attractor_obj, 100.0f, 0.0f);
  add_attractor(*attractor_obj, "Point"_key, /*strength=*/-1000.0f, /*falloff_radius=*/200.0f);
  lyr->add_object("Attractor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(attractor_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  particle_mgr->debug_step(*sc, 0.05f);
  float x = live_particles(*particle_mgr, id)[0].world_position.x;
  EXPECT_LT(x, 0.0f); // Pushed away from the attractor at x=100 -- i.e. negative.
}

TEST_F(ParticleAttractorTest, LineAttractorPullsTowardNearestSegmentPoint) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  set_position(*emitter_obj, 50.0f, 0.0f); // Directly below the segment's midpoint.
  add_emitter(*emitter_obj, /*spawn_rate=*/1000.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  // Segment from (0,50) to (100,50) -- local +X along world +X (default,
  // no rotation), length=100.
  auto attractor_obj = genie::object::create("Attractor");
  set_position(*attractor_obj, 0.0f, 50.0f);
  add_attractor(*attractor_obj, "Line"_key, /*strength=*/1000.0f, /*falloff_radius=*/200.0f, /*length=*/100.0f);
  lyr->add_object("Attractor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(attractor_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  particle_mgr->debug_step(*sc, 0.05f);
  auto p = live_particles(*particle_mgr, id)[0];
  // Closest point on the segment to (50,0) is (50,50) -- pull is purely
  // in +Y, no X component.
  EXPECT_GT(p.world_position.y, 0.0f);
  EXPECT_NEAR(p.world_position.x, 50.0f, 1e-3f);
}

TEST_F(ParticleAttractorTest, ParticleBeyondFalloffRadiusIsUnaffected) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  add_emitter(*emitter_obj, /*spawn_rate=*/1000.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  auto attractor_obj = genie::object::create("Attractor");
  set_position(*attractor_obj, 1000.0f, 0.0f); // Far outside falloff_radius.
  add_attractor(*attractor_obj, "Point"_key, /*strength=*/1000.0f, /*falloff_radius=*/200.0f);
  lyr->add_object("Attractor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(attractor_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  particle_mgr->debug_step(*sc, 0.1f);
  auto p = live_particles(*particle_mgr, id)[0];
  EXPECT_FLOAT_EQ(p.world_position.x, 0.0f);
  EXPECT_FLOAT_EQ(p.world_position.y, 0.0f);
}

TEST_F(ParticleAttractorTest, WindMovesStationaryParticle) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  add_emitter(*emitter_obj, /*spawn_rate=*/1.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  auto wind_obj = genie::object::create("Wind");
  add_wind(*wind_obj, genie::vec2{1.0f, 0.0f}, /*strength=*/50.0f);
  lyr->add_object("Wind"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wind_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // Spawns exactly one particle, then applies 1.0s of wind to it.

  auto p = live_particles(*particle_mgr, id)[0];
  EXPECT_FLOAT_EQ(p.world_position.x, 50.0f); // v=(50,0) after 1s, x = v*dt = 50.
  EXPECT_FLOAT_EQ(p.world_position.y, 0.0f);
}

TEST_F(ParticleAttractorTest, TurbulenceCausesPositionVarianceBetweenParticles) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  add_emitter(*emitter_obj, /*spawn_rate=*/200.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  auto wind_obj = genie::object::create("Wind");
  // strength=0 isolates turbulence as the only source of motion.
  add_wind(*wind_obj, genie::vec2{1.0f, 0.0f}, /*strength=*/0.0f, /*turbulence=*/10.0f);
  lyr->add_object("Wind"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wind_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // Spawns 200 particles, each perturbed once by turbulence.

  auto particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 200u);
  bool any_different = false;
  for (const auto& p : particles) {
    if (p.world_position.x != particles[0].world_position.x || p.world_position.y != particles[0].world_position.y)
      any_different = true;
  }
  EXPECT_TRUE(any_different);
}
