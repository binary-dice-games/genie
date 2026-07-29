// MIT License © 2026 Binary Dice Games
// Tests for genie::particle_manager. Milestone (a): fixed (non-random)
// spawning, straight-line motion, fixed lifetime. Milestone (b): per-spawn
// variance (life/size/tint/speed/direction ranges) via a seeded_rng. Uses
// debug_step() for every deterministic behavioral assertion (fixed dt, no
// real sleeping), mirroring test_animation_manager.cpp's
// AnimationManagerTest fixture shape.
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/vec2.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

struct ParticleManagerTest : public ::testing::Test {
  genie::event_manager_ptr events;
  genie::particle_manager_ptr particle_mgr;

  void SetUp() override {
    genie::register_engine_classes();
    events = genie::event_manager::instantiate();
    particle_mgr = genie::particle_manager::instantiate(events);
  }

  static std::pair<genie::scene_ptr, std::shared_ptr<genie::layer>> make_scene() {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    return {sc, lyr};
  }

  // life_min/max and speed_min/max default to milestone (a)'s fixed values
  // (min == max, i.e. no variance) so callers that don't care about
  // variance can omit them entirely.
  std::shared_ptr<genie::particle_emitter_component> add_emitter(genie::object& obj, float spawn_rate,
      float life_min = 2.0f, float life_max = 2.0f, float speed_min = 0.0f, float speed_max = 0.0f,
      int32_t max_particles = 500, bool playing = true) {
    auto comp = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
    (*comp)["spawn_rate"_key] = spawn_rate;
    // Named locals, not `vec2_field_view((*comp)[...]) = ...;` -- with an
    // ordinary identifier (not `this`) as the dereferenced pointer, that
    // form is a classic "most vexing parse": the compiler reads it as
    // redeclaring `comp` as "pointer to array of vec2_field_view", not as
    // constructing a temporary and assigning through it.
    genie::vec2_field_view life_view((*comp)["life"_key]);
    life_view = genie::vec2{life_min, life_max};
    genie::vec2_field_view speed_view((*comp)["initial_speed"_key]);
    speed_view = genie::vec2{speed_min, speed_max};
    (*comp)["max_particles"_key] = max_particles;
    (*comp)["playing"_key] = playing;
    obj.set_component("ParticleEmitterComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
    return comp;
  }

  static void record_calls_on(genie::object& obj, std::vector<std::string>& out) {
    obj.addMethod("on_particle_burst_complete"_key, method{[&out](dynamic&, const dynamic&) -> dynamic {
      out.push_back("fired");
      return dynamic{};
    }});
  }

  static std::vector<genie::particle_manager::particle_draw_info> live_particles(
      genie::particle_manager& mgr, bdg::bison::key_t id) {
    std::vector<genie::particle_manager::particle_draw_info> out;
    mgr.for_each_live_particle(id, [&](const genie::particle_manager::particle_draw_info& p) { out.push_back(p); });
    return out;
  }
};

} // namespace

TEST_F(ParticleManagerTest, SpawnAccumulatorProducesExactCount) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  add_emitter(*obj, /*spawn_rate=*/2.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 2u);
}

TEST_F(ParticleManagerTest, NoSpawnWhenNotPlaying) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  add_emitter(*obj, /*spawn_rate=*/5.0f, /*life_min=*/2.0f, /*life_max=*/2.0f, /*speed_min=*/0.0f,
      /*speed_max=*/0.0f, /*max_particles=*/500, /*playing=*/false);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 0u);
}

TEST_F(ParticleManagerTest, SpawnRespectsMaxParticles) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  add_emitter(*obj, /*spawn_rate=*/10.0f, /*life_min=*/2.0f, /*life_max=*/2.0f, /*speed_min=*/0.0f,
      /*speed_max=*/0.0f, /*max_particles=*/3);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 3u);
}

TEST_F(ParticleManagerTest, ParticleExpiresAfterItsLifetime) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  // spawn_rate/dt chosen so the very first debug_step() accumulates exactly
  // one spawn's worth (100 * 0.01 == 1.0) without also aging it past its
  // 1.0s life in that same call (spawn-then-integrate happen in one
  // advance() call -- see particle_manager::advance()'s doc comment).
  auto comp = add_emitter(*obj, /*spawn_rate=*/100.0f, /*life_min=*/1.0f, /*life_max=*/1.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.01f); // Spawns one particle, aged 0.01s.
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  (*comp)["playing"_key] = false; // No further spawns from here on.
  particle_mgr->debug_step(*sc, 0.5f); // Age 0.51s < life 1.0s -- still alive.
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  particle_mgr->debug_step(*sc, 1.0f); // Age 1.51s >= life 1.0s -- expires.
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 0u);
}

TEST_F(ParticleManagerTest, ParticleMovesInStraightLineAtInitialSpeed) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  // initial_direction_spread_degrees defaults to 0 -- straight-line motion
  // along local +X, unchanged from milestone (a).
  auto comp = add_emitter(*obj, /*spawn_rate=*/1.0f, /*life_min=*/5.0f, /*life_max=*/5.0f, /*speed_min=*/10.0f,
      /*speed_max=*/10.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // Spawns at (0,0), moving +X at 10 units/s.

  auto particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 1u);
  // The particle spawned mid-step and immediately advanced by the same
  // step's dt (see particle_manager::advance()'s spawn-then-integrate
  // order), so after one 1.0s debug_step() it has moved 10 world units.
  EXPECT_FLOAT_EQ(particles[0].world_position.x, 10.0f);
  EXPECT_FLOAT_EQ(particles[0].world_position.y, 0.0f);

  (*comp)["playing"_key] = false; // No further spawns; existing particle keeps moving.
  particle_mgr->debug_step(*sc, 1.0f);
  particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 1u);
  EXPECT_FLOAT_EQ(particles[0].world_position.x, 20.0f);
}

TEST_F(ParticleManagerTest, DrainEventFiresOnceWhenPausedPoolEmpties) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  // spawn_rate/dt chosen so the first debug_step() accumulates exactly one
  // spawn (10 * 0.1 == 1.0) -- see ParticleExpiresAfterItsLifetime's
  // identical reasoning.
  add_emitter(*obj, /*spawn_rate=*/10.0f, /*life_min=*/1.0f, /*life_max=*/1.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  std::vector<std::string> calls;
  record_calls_on(*obj, calls);

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.1f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  (*obj->find_component("ParticleEmitterComponent"_key))["playing"_key] = false;
  particle_mgr->debug_step(*sc, 0.5f); // Still alive (age 0.6s < life 1.0s).
  EXPECT_TRUE(calls.empty());

  particle_mgr->debug_step(*sc, 1.0f); // Now expired -- pool drains.
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 0u);
  EXPECT_EQ(calls.size(), 1u);

  particle_mgr->debug_step(*sc, 1.0f); // Still empty -- must not refire.
  EXPECT_EQ(calls.size(), 1u);
}

TEST_F(ParticleManagerTest, EmitterEvictedWhenComponentDetached) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  add_emitter(*obj, /*spawn_rate=*/1.0f, /*life_min=*/5.0f, /*life_max=*/5.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  genie::remove_collection_entry(*obj, "components"_key, "ParticleEmitterComponent"_key);
  particle_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 0u);
}

// ── Milestone (b): spawn variance ───────────────────────────────────────

TEST_F(ParticleManagerTest, SizeVarianceStaysWithinRangeAndActuallyVaries) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  auto comp = add_emitter(*obj, /*spawn_rate=*/200.0f, /*life_min=*/5.0f, /*life_max=*/5.0f);
  genie::vec2_field_view size_view((*comp)["size"_key]);
  size_view = genie::vec2{4.0f, 12.0f};
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // Spawns 200 particles.

  auto particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 200u);
  bool any_different = false;
  for (const auto& p : particles) {
    EXPECT_GE(p.size, 4.0f);
    EXPECT_LE(p.size, 12.0f);
    if (p.size != particles[0].size)
      any_different = true;
  }
  EXPECT_TRUE(any_different);
}

TEST_F(ParticleManagerTest, TintVarianceStaysWithinRangeAndActuallyVaries) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  auto comp = add_emitter(*obj, /*spawn_rate=*/200.0f, /*life_min=*/5.0f, /*life_max=*/5.0f);
  (*comp)["tint_min"_key] = std::vector<float>{1.0f, 0.0f, 0.0f, 1.0f}; // red
  (*comp)["tint_max"_key] = std::vector<float>{0.0f, 0.0f, 1.0f, 1.0f}; // blue
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // Spawns 200 particles.

  auto particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 200u);
  bool any_different = false;
  for (const auto& p : particles) {
    EXPECT_GE(p.tint.r, 0.0f);
    EXPECT_LE(p.tint.r, 1.0f);
    EXPECT_GE(p.tint.b, 0.0f);
    EXPECT_LE(p.tint.b, 1.0f);
    EXPECT_FLOAT_EQ(p.tint.g, 0.0f); // Constant across the range -- unaffected by f.
    EXPECT_FLOAT_EQ(p.tint.a, 1.0f);
    if (p.tint.r != particles[0].tint.r)
      any_different = true;
  }
  EXPECT_TRUE(any_different);
}

TEST_F(ParticleManagerTest, DirectionSpreadVariesSpawnDirection) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  auto comp = add_emitter(*obj, /*spawn_rate=*/200.0f, /*life_min=*/5.0f, /*life_max=*/5.0f, /*speed_min=*/10.0f,
      /*speed_max=*/10.0f);
  (*comp)["initial_direction_spread_degrees"_key] = 360.0f;
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // Spawns 200 particles, each moving for 1.0s at speed 10.

  auto particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 200u);
  bool any_off_axis = false;
  for (const auto& p : particles) {
    // Every particle moved exactly 10 world units from the origin this
    // step, regardless of direction.
    float dist = std::sqrt(p.world_position.x * p.world_position.x + p.world_position.y * p.world_position.y);
    EXPECT_NEAR(dist, 10.0f, 0.01f);
    if (std::abs(p.world_position.y) > 0.01f)
      any_off_axis = true;
  }
  EXPECT_TRUE(any_off_axis); // A 360-degree spread must produce some non-+X direction.
}

TEST_F(ParticleManagerTest, SameEmitterIdProducesIdenticalSpawnSequence) {
  auto [sc_a, lyr_a] = make_scene();
  auto obj_a = genie::object::create("Emitter");
  auto comp_a = add_emitter(*obj_a, /*spawn_rate=*/50.0f, /*life_min=*/5.0f, /*life_max=*/5.0f, /*speed_min=*/5.0f,
      /*speed_max=*/15.0f);
  genie::vec2_field_view size_view_a((*comp_a)["size"_key]);
  size_view_a = genie::vec2{4.0f, 12.0f};
  (*comp_a)["initial_direction_spread_degrees"_key] = 90.0f;
  lyr_a->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj_a)});
  (*obj_a)["id"_key] = bdg::bison::key_t{777U}; // Force a known, shared id.

  auto [sc_b, lyr_b] = make_scene();
  auto obj_b = genie::object::create("Emitter");
  auto comp_b = add_emitter(*obj_b, /*spawn_rate=*/50.0f, /*life_min=*/5.0f, /*life_max=*/5.0f, /*speed_min=*/5.0f,
      /*speed_max=*/15.0f);
  genie::vec2_field_view size_view_b((*comp_b)["size"_key]);
  size_view_b = genie::vec2{4.0f, 12.0f};
  (*comp_b)["initial_direction_spread_degrees"_key] = 90.0f;
  lyr_b->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj_b)});
  (*obj_b)["id"_key] = bdg::bison::key_t{777U}; // Same id as obj_a.

  auto mgr_a = genie::particle_manager::instantiate(events);
  auto mgr_b = genie::particle_manager::instantiate(events);
  mgr_a->debug_step(*sc_a, 1.0f);
  mgr_b->debug_step(*sc_b, 1.0f);

  auto particles_a = live_particles(*mgr_a, bdg::bison::key_t{777U});
  auto particles_b = live_particles(*mgr_b, bdg::bison::key_t{777U});
  ASSERT_FALSE(particles_a.empty());
  ASSERT_EQ(particles_a.size(), particles_b.size());
  for (size_t i = 0; i < particles_a.size(); ++i) {
    EXPECT_FLOAT_EQ(particles_a[i].world_position.x, particles_b[i].world_position.x);
    EXPECT_FLOAT_EQ(particles_a[i].world_position.y, particles_b[i].world_position.y);
    EXPECT_FLOAT_EQ(particles_a[i].size, particles_b[i].size);
  }
}
