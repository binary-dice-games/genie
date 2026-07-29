// MIT License © 2026 Binary Dice Games
// Tests for genie::particle_manager, milestone (a): fixed (non-random)
// spawning, straight-line motion, fixed lifetime. Uses debug_step() for
// every deterministic behavioral assertion (fixed dt, no real sleeping),
// mirroring test_animation_manager.cpp's AnimationManagerTest fixture shape.
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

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

  std::shared_ptr<genie::particle_emitter_component> add_emitter(genie::object& obj, float spawn_rate,
      float life = 2.0f, float initial_speed = 0.0f, int32_t max_particles = 500, bool playing = true) {
    auto comp = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
    (*comp)["spawn_rate"_key] = spawn_rate;
    (*comp)["life"_key] = life;
    (*comp)["initial_speed"_key] = initial_speed;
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
  add_emitter(*obj, /*spawn_rate=*/5.0f, /*life=*/2.0f, /*initial_speed=*/0.0f, /*max_particles=*/500,
      /*playing=*/false);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 0u);
}

TEST_F(ParticleManagerTest, SpawnRespectsMaxParticles) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  add_emitter(*obj, /*spawn_rate=*/10.0f, /*life=*/2.0f, /*initial_speed=*/0.0f, /*max_particles=*/3);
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
  auto comp = add_emitter(*obj, /*spawn_rate=*/100.0f, /*life=*/1.0f);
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
  auto comp = add_emitter(*obj, /*spawn_rate=*/1.0f, /*life=*/5.0f, /*initial_speed=*/10.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // Spawns at (0,0), moving +X at 10 units/s.

  std::vector<genie::particle_manager::particle_draw_info> particles;
  particle_mgr->for_each_live_particle(id, [&](const genie::particle_manager::particle_draw_info& p) {
    particles.push_back(p);
  });
  ASSERT_EQ(particles.size(), 1u);
  // The particle spawned mid-step and immediately advanced by the same
  // step's dt (see particle_manager::advance()'s spawn-then-integrate
  // order), so after one 1.0s debug_step() it has moved 10 world units.
  EXPECT_FLOAT_EQ(particles[0].world_position.x, 10.0f);
  EXPECT_FLOAT_EQ(particles[0].world_position.y, 0.0f);

  (*comp)["playing"_key] = false; // No further spawns; existing particle keeps moving.
  particle_mgr->debug_step(*sc, 1.0f);
  particles.clear();
  particle_mgr->for_each_live_particle(id, [&](const genie::particle_manager::particle_draw_info& p) {
    particles.push_back(p);
  });
  ASSERT_EQ(particles.size(), 1u);
  EXPECT_FLOAT_EQ(particles[0].world_position.x, 20.0f);
}

TEST_F(ParticleManagerTest, DrainEventFiresOnceWhenPausedPoolEmpties) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  // spawn_rate/dt chosen so the first debug_step() accumulates exactly one
  // spawn (10 * 0.1 == 1.0) -- see ParticleExpiresAfterItsLifetime's
  // identical reasoning.
  add_emitter(*obj, /*spawn_rate=*/10.0f, /*life=*/1.0f);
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
  add_emitter(*obj, /*spawn_rate=*/1.0f, /*life=*/5.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  genie::remove_collection_entry(*obj, "components"_key, "ParticleEmitterComponent"_key);
  particle_mgr->debug_step(*sc, 0.0f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 0u);
}
