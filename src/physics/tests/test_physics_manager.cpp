// MIT License © 2026 Binary Dice Games
// Tests for genie::physics_manager (DESIGN.md §14.3). Uses debug_step() for
// every deterministic behavioral assertion (fixed dt, no real sleeping --
// see debug_step()'s doc comment) and only exercises tick() itself for a
// basic "does not throw" sanity check, mirroring test_audio_manager.cpp's
// AudioManagerTest fixture shape.
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

constexpr float kFixedDt = 1.0f / 60.0f;

// genie's world is Y-down (DESIGN.md §14.4): physics_manager's default
// world gravity is {0, +10}, so "down the screen" is +y.
struct PhysicsManagerTest : public ::testing::Test {
  genie::event_manager_ptr events;
  genie::physics_manager_ptr physics;

  void SetUp() override {
    genie::register_engine_classes();
    events = genie::event_manager::instantiate();
    physics = genie::physics_manager::instantiate(events);
  }

  static std::shared_ptr<genie::object> make_object_with_pose(const std::string& name, float x, float y) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    (*pose)["position_x"_key] = x;
    (*pose)["position_y"_key] = y;
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    return obj;
  }

  static std::shared_ptr<genie::rigidbody_component> add_rigidbody(genie::object& obj, bison::key_t body_type) {
    auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = body_type;
    obj.set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
    return rb;
  }

  static float position_y(genie::object& obj) {
    auto* pose = dynamic_cast<genie::pose_component*>(obj.find_component("PoseComponent"_key));
    return (*pose)["position_y"_key].as<float>();
  }

  // Builds a single-layer scene, reused by most tests below.
  static std::pair<genie::scene_ptr, std::shared_ptr<genie::layer>> make_scene() {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    return {sc, lyr};
  }
};

} // namespace

// ── construction / tick() sanity ─────────────────────────────────────────────

TEST_F(PhysicsManagerTest, ConstructionAndTickDoesNotThrow) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  EXPECT_NO_THROW(physics->tick(*sc));
}

// ── falling body / resting position ──────────────────────────────────────────

TEST_F(PhysicsManagerTest, DynamicBoxFallsOntoStaticGroundAndComesToRest) {
  auto [sc, lyr] = make_scene();

  // Ground: static, centered at y=10, half-extents (50, 10) -- spans
  // y in [0, 20], top surface at y=0.
  auto ground = make_object_with_pose("Ground", 0.0f, 10.0f);
  add_rigidbody(*ground, "Static"_key);
  (*ground->find_component("RigidbodyComponent"_key))["width"_key] = 100.0f;
  (*ground->find_component("RigidbodyComponent"_key))["height"_key] = 20.0f;
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  // Falling box: dynamic, default 1x1 (half-extents 0.5), starting well
  // above the ground at y=-4. Should come to rest with its bottom edge on
  // the ground's top surface: center y = 0 - 0.5 = -0.5.
  auto box = make_object_with_pose("Box", 0.0f, -4.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});

  physics->debug_step(*sc, kFixedDt);
  float after_one_step = position_y(*box);
  EXPECT_GT(after_one_step, -4.0f); // moved down the screen (+y) under gravity

  for (int i = 0; i < 200; ++i)
    physics->debug_step(*sc, kFixedDt);

  EXPECT_NEAR(position_y(*box), -0.5f, 0.5f);

  auto* rb = dynamic_cast<genie::rigidbody_component*>(box->find_component("RigidbodyComponent"_key));
  EXPECT_NEAR((*rb)["velocity_y"_key].as<float>(), 0.0f, 1.0f); // settled, not still falling
}

TEST_F(PhysicsManagerTest, StaticBodyPositionIsNeverOverwritten) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 3.0f, 7.0f);
  add_rigidbody(*ground, "Static"_key);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  for (int i = 0; i < 60; ++i)
    physics->debug_step(*sc, kFixedDt);

  auto* pose = dynamic_cast<genie::pose_component*>(ground->find_component("PoseComponent"_key));
  EXPECT_FLOAT_EQ((*pose)["position_x"_key].as<float>(), 3.0f);
  EXPECT_FLOAT_EQ((*pose)["position_y"_key].as<float>(), 7.0f);
}

// ── velocity / impulse commands ──────────────────────────────────────────────

TEST_F(PhysicsManagerTest, SetLinearVelocityMovesTheBodyAgainstGravity) {
  auto [sc, lyr] = make_scene();
  auto box = make_object_with_pose("Box", 0.0f, 0.0f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});

  // First step creates the live body.
  physics->debug_step(*sc, kFixedDt);

  rb->set_linear_velocity(0.0f, -20.0f); // "up" the screen (Y-down world)
  physics->debug_step(*sc, kFixedDt);

  EXPECT_LT(position_y(*box), 0.0f); // moved up despite gravity pulling down
}

TEST_F(PhysicsManagerTest, ApplyLinearImpulseMovesTheBodyAgainstGravity) {
  auto [sc, lyr] = make_scene();
  auto box = make_object_with_pose("Box", 0.0f, 0.0f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});

  physics->debug_step(*sc, kFixedDt);

  rb->apply_linear_impulse(0.0f, -10.0f); // "up" the screen (Y-down world)
  physics->debug_step(*sc, kFixedDt);

  EXPECT_LT(position_y(*box), 0.0f);
}

// ── collision events ──────────────────────────────────────────────────────────

TEST_F(PhysicsManagerTest, CollisionBeginFiresForBothObjectsWhenBodiesTouch) {
  auto [sc, lyr] = make_scene();

  auto ground = make_object_with_pose("Ground", 0.0f, 10.0f);
  add_rigidbody(*ground, "Static"_key);
  (*ground->find_component("RigidbodyComponent"_key))["width"_key] = 100.0f;
  (*ground->find_component("RigidbodyComponent"_key))["height"_key] = 20.0f;
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  auto box = make_object_with_pose("Box", 0.0f, -4.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});

  bison::key_t ground_id = ground->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  bison::key_t box_id = box->get_as<bison::key_t>("id"_key, bison::key_t{0U});

  std::vector<genie::event> begin_events;
  events->subscribe("collision_begin"_key, [&](const genie::event& e) { begin_events.push_back(e); });

  bool saw_collision = false;
  for (int i = 0; i < 200 && !saw_collision; ++i) {
    physics->debug_step(*sc, kFixedDt);
    saw_collision = !begin_events.empty();
  }

  ASSERT_TRUE(saw_collision);
  // Both sides of the contact should have published their own event.
  bool ground_saw_box = false;
  bool box_saw_ground = false;
  for (const auto& e : begin_events) {
    if (e.source_id.id == ground_id.id && e.params && (*e.params)["other_id"_key].as<bison::key_t>().id == box_id.id)
      ground_saw_box = true;
    if (e.source_id.id == box_id.id && e.params && (*e.params)["other_id"_key].as<bison::key_t>().id == ground_id.id)
      box_saw_ground = true;
  }
  EXPECT_TRUE(ground_saw_box);
  EXPECT_TRUE(box_saw_ground);
}

// ── eviction ──────────────────────────────────────────────────────────────────

TEST_F(PhysicsManagerTest, RemovingTheObjectBetweenTicksEvictsTheLiveBodyWithNoCrash) {
  auto [sc, lyr] = make_scene();
  auto obj = make_object_with_pose("Box", 0.0f, 0.0f);
  add_rigidbody(*obj, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_live_body_count(*sc), 1u);

  // Same scene name ("" -- neither scene sets "name"), no explicit
  // physics-specific cleanup call -- mirrors
  // test_audio_manager.cpp's identical self-healing eviction test.
  auto [sc2, empty_lyr] = make_scene();
  (void)empty_lyr;

  EXPECT_NO_THROW(physics->debug_step(*sc2, kFixedDt));
  EXPECT_EQ(physics->debug_live_body_count(*sc2), 0u);
}
