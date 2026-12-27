// MIT License © 2026 Binary Dice Games
// Tests for genie::particle_manager. Milestone (a): fixed (non-random)
// spawning, straight-line motion, fixed lifetime. Milestone (b): per-spawn
// variance (life/size/tint/speed/direction ranges) via a seeded_rng.
// Milestone (c): tint/sprite-over-lifetime curves. Uses debug_step() for
// every deterministic behavioral assertion (fixed dt, no real sleeping),
// mirroring test_animation_manager.cpp's AnimationManagerTest fixture
// shape -- including its atlas-loading wait, needed here for the
// frame_curve/sprite_animation tests.
#include "tests/bake_fixture.hpp"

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
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <thread>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

constexpr const char* kParticleAtlasManifest = R"({
  "page_size": 4096,
  "channels": {"albedo": 1, "normal": 0, "depth": 0},
  "images": [
    {"name": "particle_life_01", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32, "anim": "particle_life", "frame": 1},
    {"name": "particle_life_02", "page": 0, "x": 32, "y": 0, "w": 32, "h": 32, "anim": "particle_life", "frame": 2}
  ]
})";

struct ParticleManagerTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr assets;
  genie::event_manager_ptr events;
  genie::particle_manager_ptr particle_mgr;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
    events = genie::event_manager::instantiate();
    particle_mgr = genie::particle_manager::instantiate(events, assets, nullptr);
  }

  void write_particle_atlas() {
    auto full = resource_dir / "textures/particles.atlas";
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::trunc | std::ios::binary);
    out << bdg::genie::test::baked_atlas(kParticleAtlasManifest);
  }

  void wait_for_atlas_loaded() {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      auto found = assets->find("textures/particles.atlas", "AtlasAsset"_key);
      if (found && found->get_as<bdg::bison::key_t>("state"_key, bdg::bison::key_t{0U}).id == "loaded"_key.id)
        return;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    FAIL() << "textures/particles.atlas never finished loading";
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
    obj.addMethod("on_particle_burst_complete"_rkey, method{[&out](dynamic&, const dynamic&) -> dynamic {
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

// A tick evicts what left the scene it ticks, not another scene's emitters.
TEST_F(ParticleManagerTest, TickingOneSceneKeepsAnothersParticles) {
  auto [first, first_layer] = make_scene();
  auto [second, second_layer] = make_scene();
  auto a = genie::object::create("A");
  auto b = genie::object::create("B");
  add_emitter(*a, /*spawn_rate=*/5.0f);
  add_emitter(*b, /*spawn_rate=*/5.0f);
  first_layer->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(a)});
  second_layer->add_object("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(b)});

  particle_mgr->debug_step(*first, 1.0f);
  particle_mgr->debug_step(*second, 1.0f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(a->get_as<bdg::bison::key_t>("id"_key)), 5u);
  a->remove_component("ParticleEmitterComponent"_key);
  particle_mgr->debug_step(*first, 0.1f);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(a->get_as<bdg::bison::key_t>("id"_key)), 0u);
  EXPECT_EQ(particle_mgr->debug_live_particle_count(b->get_as<bdg::bison::key_t>("id"_key)), 5u);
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

  auto mgr_a = genie::particle_manager::instantiate(events, assets, nullptr);
  auto mgr_b = genie::particle_manager::instantiate(events, assets, nullptr);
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

// ── Milestone (c): tint/sprite-over-lifetime curves ─────────────────────

TEST_F(ParticleManagerTest, TintCurveInterpolatesOverParticleAge) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  // tint_min/tint_max default to identity {1,1,1,1}, so the displayed tint
  // is exactly tint_curve's own value -- isolates the curve's effect from
  // milestone (b)'s spawn-time range sampling.
  auto comp = add_emitter(*obj, /*spawn_rate=*/1000.0f, /*life_min=*/10.0f, /*life_max=*/10.0f);
  (*comp)["tint_curve"_key] = std::vector<float>{
      0.0f, 1.0f, 0.0f, 0.0f, 1.0f, // t=0: red
      2.0f, 0.0f, 0.0f, 1.0f, 1.0f, // t=2: blue
  };
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f); // Spawns one particle, aged 0.001s (near-red).
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  (*comp)["playing"_key] = false; // No further spawns from here on.
  particle_mgr->debug_step(*sc, 0.999f); // Age ~1.0s -- curve midpoint.
  auto particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 1u);
  EXPECT_NEAR(particles[0].tint.r, 0.5f, 1e-4f);
  EXPECT_NEAR(particles[0].tint.g, 0.0f, 1e-4f);
  EXPECT_NEAR(particles[0].tint.b, 0.5f, 1e-4f);
  EXPECT_NEAR(particles[0].tint.a, 1.0f, 1e-4f);

  particle_mgr->debug_step(*sc, 1.0f); // Age 2.0s -- at/past the curve's last keyframe: holds blue.
  particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 1u);
  EXPECT_FLOAT_EQ(particles[0].tint.r, 0.0f);
  EXPECT_FLOAT_EQ(particles[0].tint.g, 0.0f);
  EXPECT_FLOAT_EQ(particles[0].tint.b, 1.0f);
  EXPECT_FLOAT_EQ(particles[0].tint.a, 1.0f);
}

TEST_F(ParticleManagerTest, EmptyTintCurveLeavesBaseTintUnchanged) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  auto comp = add_emitter(*obj, /*spawn_rate=*/1000.0f, /*life_min=*/10.0f, /*life_max=*/10.0f);
  (*comp)["tint_min"_key] = std::vector<float>{0.2f, 0.4f, 0.6f, 1.0f};
  (*comp)["tint_max"_key] = std::vector<float>{0.2f, 0.4f, 0.6f, 1.0f}; // No spawn-time variance either.
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // "tint_curve" left at its empty default.

  auto particles = live_particles(*particle_mgr, id);
  ASSERT_FALSE(particles.empty());
  // Identity multiplier (not black) -- see color4_curve::evaluate_or_identity()'s doc comment.
  EXPECT_FLOAT_EQ(particles[0].tint.r, 0.2f);
  EXPECT_FLOAT_EQ(particles[0].tint.g, 0.4f);
  EXPECT_FLOAT_EQ(particles[0].tint.b, 0.6f);
  EXPECT_FLOAT_EQ(particles[0].tint.a, 1.0f);
}

TEST_F(ParticleManagerTest, FrameCurveSelectsSpriteFrameOverParticleAge) {
  write_particle_atlas();

  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  auto comp = add_emitter(*obj, /*spawn_rate=*/1000.0f, /*life_min=*/10.0f, /*life_max=*/10.0f);
  comp->set_image("textures/particles.atlas#particle", *assets); // Triggers the atlas load.
  (*comp)["sprite_animation"_key] = std::string{"life"};
  (*comp)["frame_curve"_key] = std::vector<float>{0.0f, 0.0f, 3.0f, 1.0f}; // frame 0 until t=3, then frame 1.
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  wait_for_atlas_loaded();

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f); // Spawns one particle, aged 0.001s.
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  (*comp)["playing"_key] = false; // No further spawns from here on.
  particle_mgr->debug_step(*sc, 2.898f); // Age ~2.899s -- still before the t=3 keyframe.
  auto particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 1u);
  ASSERT_NE(comp->source(*assets).image(particles[0].frame), nullptr);
  EXPECT_EQ(comp->source(*assets).image(particles[0].frame)->name, "particle_life_01");

  particle_mgr->debug_step(*sc, 0.2f); // Age ~3.099s -- past the t=3 keyframe.
  particles = live_particles(*particle_mgr, id);
  ASSERT_EQ(particles.size(), 1u);
  ASSERT_NE(comp->source(*assets).image(particles[0].frame), nullptr);
  EXPECT_EQ(comp->source(*assets).image(particles[0].frame)->name, "particle_life_02");
}

TEST_F(ParticleManagerTest, NoSpriteAnimationShowsFrameZero) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  add_emitter(*obj, /*spawn_rate=*/1.0f, /*life_min=*/5.0f, /*life_max=*/5.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 1.0f); // "sprite_animation"/"frame_curve" left at their empty defaults.

  auto particles = live_particles(*particle_mgr, id);
  ASSERT_FALSE(particles.empty());
  // The emitter's source is its plain image: a sequence of one.
  EXPECT_EQ(particles[0].frame, 0);
}

// ── particle_emitter_component cached accessors ──────────────────────────────
//
// Component-level unit tests for the cached read accessors particle_manager's
// advance() reads through (component.hpp's "Hot field pointer cache" section)
// -- direct field read/write, no scene/manager plumbing needed.

TEST_F(ParticleManagerTest, EmitterCachedAccessorsMatchTheirRegisteredDefaults) {
  auto comp =
      dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
  ASSERT_NE(comp, nullptr);
  EXPECT_TRUE(comp->playing());
  EXPECT_FLOAT_EQ(comp->spawn_rate(), 10.0f);
  EXPECT_EQ(comp->max_particles(), 500);
  EXPECT_FLOAT_EQ(comp->initial_direction_spread_degrees(), 0.0f);
  EXPECT_FLOAT_EQ(comp->initial_speed().x, 0.0f);
  EXPECT_FLOAT_EQ(comp->life().x, 2.0f);
  EXPECT_FLOAT_EQ(comp->size().x, 8.0f);
  EXPECT_FLOAT_EQ(comp->tint_min().r, 1.0f);
  EXPECT_FLOAT_EQ(comp->tint_max().a, 1.0f);
  EXPECT_EQ(comp->sprite_animation(), "");
  EXPECT_TRUE(comp->frame_curve().empty());
  EXPECT_TRUE(comp->tint_curve().empty());
  EXPECT_FLOAT_EQ(comp->bounds().min.x, -1000.0f);
  EXPECT_EQ(comp->bounds_mode().id, "Kill"_key.id);
  EXPECT_FALSE(comp->collide_with_geometry());
  EXPECT_FLOAT_EQ(comp->collision_bounce(), 0.5f);
}

TEST_F(ParticleManagerTest, EmitterCachedAccessorsSurviveWritesAfterFirstRead) {
  auto comp =
      dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
  // Warm every cached field* -- mirrors particle_manager::advance()'s own
  // read order -- before writing through a plain field.
  EXPECT_TRUE(comp->playing());
  EXPECT_FLOAT_EQ(comp->spawn_rate(), 10.0f);
  EXPECT_EQ(comp->max_particles(), 500);
  EXPECT_FLOAT_EQ(comp->initial_direction_spread_degrees(), 0.0f);
  (void)comp->initial_speed();
  (void)comp->life();
  (void)comp->size();
  (void)comp->tint_min();
  (void)comp->tint_max();
  EXPECT_EQ(comp->sprite_animation(), "");
  (void)comp->frame_curve();
  (void)comp->tint_curve();
  (void)comp->bounds();
  EXPECT_EQ(comp->bounds_mode().id, "Kill"_key.id);
  EXPECT_FALSE(comp->collide_with_geometry());
  EXPECT_FLOAT_EQ(comp->collision_bounce(), 0.5f);

  (*comp)["playing"_key] = false;
  (*comp)["spawn_rate"_key] = 20.0f;
  (*comp)["max_particles"_key] = int32_t{50};
  (*comp)["initial_direction_spread_degrees"_key] = 45.0f;
  (*comp)["initial_speed"_key] = std::vector<float>{1.0f, 2.0f};
  (*comp)["life"_key] = std::vector<float>{3.0f, 4.0f};
  (*comp)["size"_key] = std::vector<float>{16.0f, 32.0f};
  (*comp)["tint_min"_key] = std::vector<float>{0.1f, 0.2f, 0.3f, 0.4f};
  (*comp)["tint_max"_key] = std::vector<float>{0.5f, 0.6f, 0.7f, 0.8f};
  (*comp)["sprite_animation"_key] = std::string{"life"};
  (*comp)["frame_curve"_key] = std::vector<float>{0.0f, 0.0f, 1.0f, 1.0f};
  (*comp)["tint_curve"_key] = std::vector<float>{0.0f, 1.0f, 1.0f, 1.0f, 1.0f};
  (*comp)["bounds"_key] = std::vector<float>{-1.0f, -2.0f, 3.0f, 4.0f};
  (*comp)["bounds_mode"_key] = "Clamp"_key;
  (*comp)["collide_with_geometry"_key] = true;
  (*comp)["collision_bounce"_key] = 0.9f;

  EXPECT_FALSE(comp->playing());
  EXPECT_FLOAT_EQ(comp->spawn_rate(), 20.0f);
  EXPECT_EQ(comp->max_particles(), 50);
  EXPECT_FLOAT_EQ(comp->initial_direction_spread_degrees(), 45.0f);
  EXPECT_FLOAT_EQ(comp->initial_speed().x, 1.0f);
  EXPECT_FLOAT_EQ(comp->initial_speed().y, 2.0f);
  EXPECT_FLOAT_EQ(comp->life().x, 3.0f);
  EXPECT_FLOAT_EQ(comp->life().y, 4.0f);
  EXPECT_FLOAT_EQ(comp->size().x, 16.0f);
  EXPECT_FLOAT_EQ(comp->size().y, 32.0f);
  EXPECT_FLOAT_EQ(comp->tint_min().r, 0.1f);
  EXPECT_FLOAT_EQ(comp->tint_max().a, 0.8f);
  EXPECT_EQ(comp->sprite_animation(), "life");
  EXPECT_EQ(comp->frame_curve().size(), 2u);
  EXPECT_EQ(comp->tint_curve().size(), 1u);
  EXPECT_FLOAT_EQ(comp->bounds().min.x, -1.0f);
  EXPECT_FLOAT_EQ(comp->bounds().max.y, 4.0f);
  EXPECT_EQ(comp->bounds_mode().id, "Clamp"_key.id);
  EXPECT_TRUE(comp->collide_with_geometry());
  EXPECT_FLOAT_EQ(comp->collision_bounce(), 0.9f);
}

// ── particle_attractor_component / particle_force_field_component ───────────

TEST_F(ParticleManagerTest, AttractorAndForceFieldCachedAccessorsSurviveWritesAfterFirstRead) {
  auto att =
      dynamic::instantiate<genie::particle_attractor_component>("genie"_key, "ParticleAttractorComponent"_key);
  EXPECT_EQ(att->shape().id, "Point"_key.id); // Warm every cached field*.
  EXPECT_FLOAT_EQ(att->strength(), 100.0f);
  EXPECT_FLOAT_EQ(att->falloff_radius(), 200.0f);
  EXPECT_FLOAT_EQ(att->length(), 200.0f);

  (*att)["shape"_key] = "Line"_key;
  (*att)["strength"_key] = -50.0f;
  (*att)["falloff_radius"_key] = 10.0f;
  (*att)["length"_key] = 5.0f;

  EXPECT_EQ(att->shape().id, "Line"_key.id);
  EXPECT_FLOAT_EQ(att->strength(), -50.0f);
  EXPECT_FLOAT_EQ(att->falloff_radius(), 10.0f);
  EXPECT_FLOAT_EQ(att->length(), 5.0f);

  auto wind = dynamic::instantiate<genie::particle_force_field_component>(
      "genie"_key, "ParticleForceFieldComponent"_key);
  EXPECT_FLOAT_EQ(wind->direction().x, 1.0f); // Warm every cached field*.
  EXPECT_FLOAT_EQ(wind->strength(), 50.0f);
  EXPECT_FLOAT_EQ(wind->turbulence(), 0.0f);

  (*wind)["direction"_key] = std::vector<float>{0.0f, 1.0f};
  (*wind)["strength"_key] = 5.0f;
  (*wind)["turbulence"_key] = 2.0f;

  EXPECT_FLOAT_EQ(wind->direction().y, 1.0f);
  EXPECT_FLOAT_EQ(wind->strength(), 5.0f);
  EXPECT_FLOAT_EQ(wind->turbulence(), 2.0f);
}

// spec/66 REN-7: the drawing order is the birth order, and the emitter is
// culled by what its particles cover.
TEST_F(ParticleManagerTest, SurvivorsStayOldestFirstAndHaveBounds) {
  auto [sc, lyr] = make_scene();
  auto obj = genie::object::create("Emitter");
  // Lives of one to three seconds: particles die out of birth order.
  add_emitter(*obj, /*spawn_rate=*/10.0f, /*life_min=*/1.0f, /*life_max=*/3.0f, /*speed_min=*/10.0f,
      /*speed_max=*/20.0f);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  const bdg::bison::key_t id = obj->get_as<bdg::bison::key_t>("id"_key);
  EXPECT_FALSE(particle_mgr->live_bounds(id).has_value());

  for (int i = 0; i < 30; ++i)
    particle_mgr->debug_step(*sc, 0.1f);

  const auto particles = live_particles(*particle_mgr, id);
  ASSERT_GT(particles.size(), 1u);
  const auto bounds = particle_mgr->live_bounds(id);
  ASSERT_TRUE(bounds.has_value());
  for (size_t i = 0; i < particles.size(); ++i) {
    if (i > 0)
      EXPECT_GE(particles[i - 1].age, particles[i].age) << i;
    EXPECT_GE(particles[i].world_position.x - particles[i].size * 0.5f, bounds->min.x);
    EXPECT_LE(particles[i].world_position.x + particles[i].size * 0.5f, bounds->max.x);
    EXPECT_GE(particles[i].world_position.y - particles[i].size * 0.5f, bounds->min.y);
    EXPECT_LE(particles[i].world_position.y + particles[i].size * 0.5f, bounds->max.y);
  }
}
