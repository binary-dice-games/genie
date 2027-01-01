// MIT License © 2026 Binary Dice Games
// Tests for particle_emitter_component's "bounds"/"bounds_mode" and
// "collide_with_geometry"/"collision_bounce" fields (milestone (e)). Uses
// debug_step() for every deterministic behavioral assertion, mirroring
// test_particle_attractor.cpp's fixture shape. The collision tests share one
// scene between a particle_manager and a physics_manager, stepping the
// physics_manager first each tick so the particle_manager's same-tick
// query_static_overlap() call reads a body that already exists -- matching
// physics_manager::query_static_overlap()'s documented one-frame-lag
// contract (particle_manager::tick() runs before physics_manager::tick() in
// the real per-frame call order too).
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/vec2.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

struct ParticleBoundsTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  genie::asset_manager_ptr assets;
  genie::event_manager_ptr events;
  genie::physics_manager_ptr physics;
  genie::particle_manager_ptr particle_mgr;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{1};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
    auto resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
    assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
    events = genie::event_manager::instantiate();
    physics = genie::physics_manager::instantiate(events);
    particle_mgr = genie::particle_manager::instantiate(events, assets, physics);
  }

  static std::pair<genie::scene_ptr, std::shared_ptr<genie::layer>> make_scene() {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    return {sc, lyr};
  }

  static void set_position(genie::object& obj, float x, float y) {
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    obj.set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    pose->set_position(x, y);
  }

  static std::shared_ptr<genie::rigidbody_component> add_rigidbody(genie::object& obj, bison::key_t body_type) {
    auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = body_type;
    obj.set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
    return rb;
  }

  // Spawns exactly one particle per debug_step() call (spawn_rate=1000 with
  // a tiny dt), moving at (speed, 0) so bounds/collision behavior is easy to
  // reason about along a single axis.
  std::shared_ptr<genie::particle_emitter_component> add_emitter(
      genie::object& obj, float speed, genie::rect bounds, bdg::bison::key_t bounds_mode,
      bool collide_with_geometry = false, float collision_bounce = 0.5f) {
    auto comp = dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key);
    (*comp)["spawn_rate"_key] = 1000.0f;
    genie::vec2_field_view life_view((*comp)["life"_key]);
    life_view = genie::vec2{5.0f, 5.0f};
    genie::vec2_field_view speed_view((*comp)["initial_speed"_key]);
    speed_view = genie::vec2{speed, speed};
    genie::rect_field_view bounds_view((*comp)["bounds"_key]);
    bounds_view = bounds;
    (*comp)["bounds_mode"_key] = bounds_mode;
    (*comp)["collide_with_geometry"_key] = collide_with_geometry;
    (*comp)["collision_bounce"_key] = collision_bounce;
    obj.set_component("ParticleEmitterComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(comp)});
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

// ── bounds ────────────────────────────────────────────────────────────────────

TEST_F(ParticleBoundsTest, BoundsKillRemovesParticleOutsideRect) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  add_emitter(*emitter_obj, /*speed=*/100.0f, genie::rect{{-10.0f, -10.0f}, {10.0f, 10.0f}}, "Kill"_key);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f); // Spawns one particle at (0,0).
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  particle_mgr->debug_step(*sc, 1.0f); // Moves to x=100, well past bounds.max.x=10.
  EXPECT_EQ(particle_mgr->debug_live_particle_count(id), 0u);
}

TEST_F(ParticleBoundsTest, BoundsClampKeepsParticleInsideRectAndZerosOutwardVelocity) {
  auto [sc, lyr] = make_scene();
  auto emitter_obj = genie::object::create("Emitter");
  auto comp = add_emitter(*emitter_obj, /*speed=*/100.0f, genie::rect{{-10.0f, -10.0f}, {10.0f, 10.0f}}, "Clamp"_key);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  particle_mgr->debug_step(*sc, 0.001f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);
  (*comp)["playing"_key] = false; // No further spawns -- isolate the one particle under test.

  particle_mgr->debug_step(*sc, 1.0f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);
  auto p = live_particles(*particle_mgr, id)[0];
  EXPECT_FLOAT_EQ(p.world_position.x, 10.0f); // Clamped to bounds.max.x.
  EXPECT_FLOAT_EQ(p.world_position.y, 0.0f);

  // A further step must not push the particle past the boundary again --
  // the outward (+x) velocity component was zeroed on clamp.
  particle_mgr->debug_step(*sc, 1.0f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);
  EXPECT_FLOAT_EQ(live_particles(*particle_mgr, id)[0].world_position.x, 10.0f);
}

TEST_F(ParticleBoundsTest, WithoutBoundsThereIsNoLimit) {
  const genie::rect unset =
      dynamic::instantiate<genie::particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key)->bounds();
  const genie::rect no_height{{-10.0f, 0.0f}, {10.0f, 0.0f}};
  for (const genie::rect& bounds : {unset, no_height})
    for (const bison::key_t mode : {"Kill"_key, "Clamp"_key}) {
      auto [sc, lyr] = make_scene();
      auto obj = genie::object::create("Emitter");
      set_position(*obj, 50000.0f, -50000.0f);
      auto comp = add_emitter(*obj, /*speed=*/100.0f, bounds, mode);
      lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
      const auto id = obj->get_as<bison::key_t>("id"_key);
      particle_mgr->debug_step(*sc, 0.001f);
      (*comp)["playing"_key] = false;
      particle_mgr->debug_step(*sc, 1.0f);
      const auto live = live_particles(*particle_mgr, id);
      ASSERT_EQ(live.size(), 1u);
      EXPECT_NEAR(live[0].world_position.x, 50100.0f, 1.0f);
      EXPECT_NEAR(live[0].world_position.y, -50000.0f, 1.0f);
    }
}

// ── collision ─────────────────────────────────────────────────────────────────

TEST_F(ParticleBoundsTest, CollisionBounceReflectsVelocityOffStaticBody) {
  auto [sc, lyr] = make_scene();

  // Static 1x1 box directly in the particle's path, well inside the
  // generous default bounds so bounds never interferes with this test.
  auto wall = genie::object::create("Wall");
  set_position(*wall, 5.0f, 0.0f);
  add_rigidbody(*wall, "Static"_key);
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});

  auto emitter_obj = genie::object::create("Emitter");
  auto comp = add_emitter(*emitter_obj, /*speed=*/50.0f, genie::rect{{-1000.0f, -1000.0f}, {1000.0f, 1000.0f}},
      "Kill"_key, /*collide_with_geometry=*/true);
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  physics->debug_step(*sc, 1.0f / 60.0f); // Creates the wall's Box2D body.
  particle_mgr->debug_step(*sc, 0.001f); // Spawns one particle at (0,0), vx=50.
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);
  (*comp)["playing"_key] = false; // No further spawns -- isolate the one particle under test.

  // Advance until the particle reaches the wall's position and bounces.
  for (int i = 0; i < 20 && particle_mgr->debug_live_particle_count(id) == 1u; ++i) {
    physics->debug_step(*sc, 1.0f / 60.0f);
    particle_mgr->debug_step(*sc, 1.0f / 60.0f);
  }
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  auto p = live_particles(*particle_mgr, id)[0];
  // The particle started moving in +x toward the wall; a bounce reflects it
  // back, so it must not have crossed the wall's far side.
  EXPECT_LT(p.world_position.x, 5.5f);
}

TEST_F(ParticleBoundsTest, CollisionDisabledPassesThroughByDefault) {
  auto [sc, lyr] = make_scene();

  auto wall = genie::object::create("Wall");
  set_position(*wall, 5.0f, 0.0f);
  add_rigidbody(*wall, "Static"_key);
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});

  auto emitter_obj = genie::object::create("Emitter");
  auto comp = add_emitter(*emitter_obj, /*speed=*/50.0f, genie::rect{{-1000.0f, -1000.0f}, {1000.0f, 1000.0f}},
      "Kill"_key, /*collide_with_geometry=*/false); // Default: opt-out.
  lyr->add_object("Emitter"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(emitter_obj)});

  bdg::bison::key_t id = emitter_obj->get_as<bdg::bison::key_t>("id"_key);
  physics->debug_step(*sc, 1.0f / 60.0f);
  particle_mgr->debug_step(*sc, 0.001f);
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);
  (*comp)["playing"_key] = false; // No further spawns -- isolate the one particle under test.

  for (int i = 0; i < 20; ++i) {
    physics->debug_step(*sc, 1.0f / 60.0f);
    particle_mgr->debug_step(*sc, 1.0f / 60.0f);
  }
  ASSERT_EQ(particle_mgr->debug_live_particle_count(id), 1u);

  // Unaffected by the nearby static body -- straight-line motion the whole
  // way, well past the wall's x position.
  auto p = live_particles(*particle_mgr, id)[0];
  EXPECT_GT(p.world_position.x, 5.5f);
}
