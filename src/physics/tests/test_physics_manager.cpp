// MIT License © 2026 Binary Dice Games
// Tests for genie::physics_manager (spec/11_physics/DESIGN.md's
// "`physics_manager`" section). Uses debug_step() for every deterministic
// behavioral assertion (fixed dt, no real sleeping -- see debug_step()'s doc
// comment) and only exercises tick() itself for a basic "does not throw" sanity
// check, mirroring test_audio_manager.cpp's AudioManagerTest fixture shape.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/config/config.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/floor_agent_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

constexpr float kFixedDt = 1.0f / 60.0f;

// genie's world is Y-down (spec/11_physics/DESIGN.md's "`physics_manager`"
// section): physics_manager's default world gravity is {0, +10}, so "down the
// screen" is +y.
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
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    return obj;
  }

  static std::shared_ptr<genie::rigidbody_component> add_rigidbody(genie::object& obj, bison::key_t body_type) {
    auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = body_type;
    obj.set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
    return rb;
  }

  // width/height default to a generous 10x10 box, big enough that a visitor
  // placed anywhere near the trigger's own object position overlaps it.
  static std::shared_ptr<genie::trigger_component> add_trigger(genie::object& obj, float width = 10.0f,
                                                                 float height = 10.0f) {
    auto tr = dynamic::instantiate<genie::trigger_component>("genie"_key, "TriggerComponent"_key);
    (*tr)["width"_key] = width;
    (*tr)["height"_key] = height;
    obj.set_component("TriggerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(tr)});
    return tr;
  }

  // Attaches a per-instance "on_enter"/"on_exit" bison method to @p obj that
  // appends the event's "other_id" param to @p out -- the test-side half of
  // the "registering a callback in the object" contract
  // spec/11_physics/DESIGN.md's "Trigger volumes" section describes
  // (obj.addMethod(), not a class-level subclass, since a test has no reason to
  // register a whole new bison class).
  static void record_calls_on(genie::object& obj, bison::key_t method_name, std::vector<bison::key_t>& out) {
    obj.addMethod(
        method_name, method{[&out](dynamic&, const dynamic& p) -> dynamic {
          out.push_back(p.as<bison::key_t>("other_id"_key));
          return dynamic{};
        }});
  }

  static genie::vec2 velocity_of(genie::rigidbody_component& rb) {
    return static_cast<genie::vec2>(genie::vec2_field_view(rb["velocity"_key]));
  }

  static float position_y(genie::object& obj) {
    auto* pose = dynamic_cast<genie::pose_component*>(obj.find_component("PoseComponent"_key));
    return static_cast<genie::vec2>(genie::vec2_field_view((*pose)["position"_key])).y;
  }

  // Builds a single-layer scene, reused by most tests below.
  static std::pair<genie::scene_ptr, std::shared_ptr<genie::layer>> make_scene() {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    // The scene grid matches the test tilesets' tile size (spec/56_scene_grid).
    (*sc)["cell_size"_key] = 1.0f;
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
  genie::vec2 velocity = static_cast<genie::vec2>(genie::vec2_field_view((*rb)["velocity"_key]));
  EXPECT_NEAR(velocity.y, 0.0f, 1.0f); // settled, not still falling
}

TEST_F(PhysicsManagerTest, ColliderOffsetShiftsTheShapeRelativeToTheObjectOrigin) {
  auto [sc, lyr] = make_scene();

  // Ground top surface at y=0.
  auto ground = make_object_with_pose("Ground", 0.0f, 10.0f);
  add_rigidbody(*ground, "Static"_key);
  (*ground->find_component("RigidbodyComponent"_key))["width"_key] = 100.0f;
  (*ground->find_component("RigidbodyComponent"_key))["height"_key] = 20.0f;
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  // A 1x1 box whose collider centre is 2 units *above* its origin (-y) rests
  // with the origin 2 units below the centre: origin y = 0 - 0.5 + 2 = 1.5.
  auto box = make_object_with_pose("Box", 0.0f, -4.0f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  genie::vec2_field_view offset((*rb)["offset"_key]);
  offset = genie::vec2{0.0f, -2.0f};
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});

  for (int i = 0; i < 300; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(position_y(*box), 1.5f, 0.3f);
}

TEST_F(PhysicsManagerTest, AMirroredBodyKeepsItsRotationAndMirrorsItsOffset) {
  auto [sc, lyr] = make_scene();
  auto obj = make_object_with_pose("Body", 0.0f, 0.0f);
  auto rb = add_rigidbody(*obj, "Dynamic"_key);
  (*rb)["gravity_scale"_key] = 0.0f;
  (*rb)["offset"_key] = std::vector<float>{3.0f, -2.0f};
  obj->pose()->set_scale(-1.0f, 1.0f);
  lyr->add_object("Body"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  physics->debug_step(*sc, kFixedDt);
  physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(obj->pose()->as<float>("rotation"_key), 0.0f, 1e-4f);
  EXPECT_TRUE(physics->ray_cast(*sc, {-3.0f, -9.0f}, {-3.0f, 9.0f}));
  EXPECT_FALSE(physics->ray_cast(*sc, {3.0f, -9.0f}, {3.0f, 9.0f}));

  // Turned round while playing, as a character that walks the other way.
  obj->pose()->set_scale(1.0f, 1.0f);
  physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(obj->pose()->as<float>("rotation"_key), 0.0f, 1e-4f);
  EXPECT_TRUE(physics->ray_cast(*sc, {3.0f, -9.0f}, {3.0f, 9.0f}));
  EXPECT_FALSE(physics->ray_cast(*sc, {-3.0f, -9.0f}, {-3.0f, 9.0f}));
}

TEST_F(PhysicsManagerTest, SetLinearVelocityReadsBackBeforeTheNextStep) {
  auto obj = make_object_with_pose("Body", 0.0f, 0.0f);
  auto rb = add_rigidbody(*obj, "Dynamic"_key);
  rb->set_linear_velocity(3.0f, -4.0f);
  EXPECT_EQ(velocity_of(*rb).x, 3.0f);
  EXPECT_EQ(velocity_of(*rb).y, -4.0f);
}

TEST_F(PhysicsManagerTest, TriggerOffsetMovesAndMirrorsWithTheObject) {
  auto [sc, lyr] = make_scene();
  auto zone = make_object_with_pose("Zone", 0.0f, 0.0f);
  auto tr = add_trigger(*zone, 2.0f, 2.0f);
  (*tr)["offset"_key] = std::vector<float>{10.0f, 0.0f};
  auto visitor = make_object_with_pose("Visitor", 10.0f, 0.0f);
  auto rb = add_rigidbody(*visitor, "Dynamic"_key);
  (*rb)["gravity_scale"_key] = 0.0f;
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});
  lyr->add_object("Visitor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visitor)});
  std::vector<bison::key_t> entered, left;
  record_calls_on(*zone, "on_enter"_rkey, entered);
  record_calls_on(*zone, "on_exit"_rkey, left);
  for (int i = 0; i < 3; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(entered.size(), 1u);
  EXPECT_TRUE(left.empty());
  zone->pose()->set_scale(-1.0f, 1.0f); // now at -10
  for (int i = 0; i < 3; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(left.size(), 1u);
}

TEST_F(PhysicsManagerTest, ResetWorldsRestartsTheSimulationFromSceneState) {
  auto [sc, lyr] = make_scene();
  auto box = make_object_with_pose("Box", 0.0f, -4.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});

  for (int i = 0; i < 60; ++i)
    physics->debug_step(*sc, kFixedDt);
  ASSERT_GT(position_y(*box), -3.0f); // fell

  // Like play-mode Stop: the scene is restored, then the worlds are reset.
  dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key))->set_position(0.0f, -4.0f);
  physics->reset_worlds();
  physics->debug_step(*sc, kFixedDt);

  // Restarted at rest from y=-4 (one step of gravity), not still falling.
  EXPECT_NEAR(position_y(*box), -4.0f, 0.1f);
}

TEST_F(PhysicsManagerTest, StaticBodyPositionIsNeverOverwritten) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 3.0f, 7.0f);
  add_rigidbody(*ground, "Static"_key);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  for (int i = 0; i < 60; ++i)
    physics->debug_step(*sc, kFixedDt);

  auto* pose = dynamic_cast<genie::pose_component*>(ground->find_component("PoseComponent"_key));
  genie::vec2 position = static_cast<genie::vec2>(genie::vec2_field_view((*pose)["position"_key]));
  EXPECT_FLOAT_EQ(position.x, 3.0f);
  EXPECT_FLOAT_EQ(position.y, 7.0f);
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

// ── trigger events (spec/11_physics/DESIGN.md) ──────────────────────────────

TEST_F(PhysicsManagerTest, TriggerEnterFiresOnEnterMethodAndEventOnBothSidesWhenAlreadyOverlapping) {
  auto [sc, lyr] = make_scene();

  // Trigger-only "Zone" object -- no RigidbodyComponent -- proves a trigger
  // volume needs no physical collider on the same object.
  auto zone = make_object_with_pose("Zone", 0.0f, 0.0f);
  add_trigger(*zone);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});

  // Visitor starts already inside the zone (Static, no movement needed).
  auto visitor = make_object_with_pose("Visitor", 0.0f, 0.0f);
  add_rigidbody(*visitor, "Static"_key);
  lyr->add_object("Visitor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visitor)});

  bison::key_t zone_id = zone->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  bison::key_t visitor_id = visitor->get_as<bison::key_t>("id"_key, bison::key_t{0U});

  std::vector<bison::key_t> zone_saw, visitor_saw;
  record_calls_on(*zone, "on_enter"_key, zone_saw);
  record_calls_on(*visitor, "on_enter"_key, visitor_saw);

  std::vector<genie::event> enter_events;
  events->subscribe("trigger_enter"_key, [&](const genie::event& e) { enter_events.push_back(e); });

  physics->debug_step(*sc, kFixedDt);

  // Bison method calling: both objects got called with the other's id.
  ASSERT_EQ(zone_saw.size(), 1u);
  EXPECT_EQ(zone_saw[0].id, visitor_id.id);
  ASSERT_EQ(visitor_saw.size(), 1u);
  EXPECT_EQ(visitor_saw[0].id, zone_id.id);

  // event_manager channel: one "trigger_enter" per side.
  bool zone_saw_event = false, visitor_saw_event = false;
  for (const auto& e : enter_events) {
    if (e.source_id.id == zone_id.id && e.params && (*e.params)["other_id"_key].as<bison::key_t>().id == visitor_id.id)
      zone_saw_event = true;
    if (e.source_id.id == visitor_id.id && e.params &&
        (*e.params)["other_id"_key].as<bison::key_t>().id == zone_id.id)
      visitor_saw_event = true;
  }
  EXPECT_TRUE(zone_saw_event);
  EXPECT_TRUE(visitor_saw_event);
}

TEST_F(PhysicsManagerTest, TriggerExitFiresOnExitMethodAndEventWhenVisitorLeaves) {
  auto [sc, lyr] = make_scene();

  auto zone = make_object_with_pose("Zone", 0.0f, 0.0f);
  add_trigger(*zone);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});

  auto visitor = make_object_with_pose("Visitor", 0.0f, 0.0f);
  auto rb = add_rigidbody(*visitor, "Kinematic"_key);
  lyr->add_object("Visitor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visitor)});

  bison::key_t zone_id = zone->get_as<bison::key_t>("id"_key, bison::key_t{0U});
  bison::key_t visitor_id = visitor->get_as<bison::key_t>("id"_key, bison::key_t{0U});

  std::vector<bison::key_t> zone_exit_saw, visitor_exit_saw;
  record_calls_on(*zone, "on_exit"_key, zone_exit_saw);
  record_calls_on(*visitor, "on_exit"_key, visitor_exit_saw);

  // First step: creates both bodies, still overlapping (enter, not tested
  // here -- see the dedicated enter test above).
  physics->debug_step(*sc, kFixedDt);

  // Drive the visitor far away from the zone.
  rb->set_linear_velocity(200.0f, 0.0f);

  bool saw_exit = false;
  for (int i = 0; i < 60 && !saw_exit; ++i) {
    physics->debug_step(*sc, kFixedDt);
    saw_exit = !zone_exit_saw.empty();
  }

  ASSERT_TRUE(saw_exit);
  EXPECT_EQ(zone_exit_saw[0].id, visitor_id.id);
  ASSERT_EQ(visitor_exit_saw.size(), 1u);
  EXPECT_EQ(visitor_exit_saw[0].id, zone_id.id);
}

TEST_F(PhysicsManagerTest, TriggerVsTriggerOverlapNotifiesEachSideExactlyOnce) {
  auto [sc, lyr] = make_scene();

  // Two trigger-only objects overlapping each other: Box2D's sensor system
  // runs each sensor's own query independently, so this produces *two* raw
  // b2SensorBeginTouchEvent entries for the same overlap
  // (spec/11_physics/DESIGN.md's "Trigger volumes" section) -- physics_manager
  // must still only call on_enter/send "trigger_enter" once per side, not
  // twice.
  auto a = make_object_with_pose("A", 0.0f, 0.0f);
  add_trigger(*a);
  lyr->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(a)});

  auto b = make_object_with_pose("B", 0.0f, 0.0f);
  add_trigger(*b);
  lyr->add_object("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(b)});

  std::vector<bison::key_t> a_saw, b_saw;
  record_calls_on(*a, "on_enter"_key, a_saw);
  record_calls_on(*b, "on_enter"_key, b_saw);

  int enter_event_count = 0;
  events->subscribe("trigger_enter"_key, [&](const genie::event&) { ++enter_event_count; });

  physics->debug_step(*sc, kFixedDt);

  EXPECT_EQ(a_saw.size(), 1u);
  EXPECT_EQ(b_saw.size(), 1u);
  EXPECT_EQ(enter_event_count, 2); // one per side, not four
}

namespace {

/// @brief An L: a bar 40 wide and 10 high, with a leg down its left end.
const std::vector<float> kTriggerL{0, 0, 40, 0, 40, 10, 10, 10, 10, 30, 0, 30};

} // namespace

// A visitor is put at a place and the counts of on_enter and on_exit there
// are compared (spec/74_shapes/DESIGN.md section 4).
struct TriggerShapeTest : public PhysicsManagerTest {
  std::shared_ptr<genie::trigger_component> trigger;
  std::shared_ptr<genie::object> zone, visitor;
  genie::pose_component* visitor_pose = nullptr;
  std::vector<bison::key_t> entered, exited;
  genie::scene_ptr sc;
  std::shared_ptr<genie::layer> lyr;

  void build(bool vertical = false) {
    std::tie(sc, lyr) = make_scene();
    if (vertical)
      (*sc)["physics_plane"_key] = "Vertical"_key;
    zone = make_object_with_pose("Zone", 0.0f, 0.0f);
    trigger = add_trigger(*zone);
    lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});
    visitor = make_object_with_pose("V", 500.0f, 0.0f);
    add_trigger(*visitor, 2.0f, 2.0f);
    visitor_pose = visitor->component_as<genie::pose_component>();
    lyr->add_object("V"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visitor)});
    record_calls_on(*zone, "on_enter"_key, entered);
    record_calls_on(*zone, "on_exit"_key, exited);
  }

  void step_with_visitor_at(float x, float y) {
    visitor_pose->set_position(x, y);
    physics->debug_step(*sc, kFixedDt);
  }
};

TEST_F(TriggerShapeTest, AConcaveTriggerFollowsItsOutline) {
  build();
  (*trigger)["shape"_key] = "Polygon"_key;
  (*trigger)["points"_key] = kTriggerL;
  step_with_visitor_at(30, 20); // in the notch
  EXPECT_TRUE(entered.empty());
  step_with_visitor_at(30, 5);
  EXPECT_EQ(entered.size(), 1u);
  // Along the bar and down the leg: from piece to piece, never outside.
  for (float x = 30; x >= 5; x -= 1)
    step_with_visitor_at(x, 5);
  for (float y = 5; y <= 25; y += 1)
    step_with_visitor_at(5, y);
  EXPECT_EQ(entered.size(), 1u);
  EXPECT_TRUE(exited.empty());
  step_with_visitor_at(30, 20);
  EXPECT_EQ(exited.size(), 1u);
}

TEST_F(TriggerShapeTest, ASmoothTriggerIsClosed) {
  build();
  (*trigger)["shape"_key] = "Spline"_key;
  (*trigger)["points"_key] = std::vector<float>{-20, 0, 0, -20, 20, 0, 0, 20};
  step_with_visitor_at(0, 0);
  EXPECT_EQ(entered.size(), 1u);
  step_with_visitor_at(18, 18);
  EXPECT_EQ(exited.size(), 1u);
}

TEST_F(TriggerShapeTest, ResizingDuringPlayEntersAndExits) {
  build();
  step_with_visitor_at(20, 0);
  EXPECT_TRUE(entered.empty());
  (*trigger)["width"_key] = 60.0f;
  step_with_visitor_at(20, 0);
  EXPECT_EQ(entered.size(), 1u);
  (*trigger)["width"_key] = 50.0f; // built again around it: neither
  step_with_visitor_at(20, 0);
  step_with_visitor_at(20, 0);
  EXPECT_EQ(entered.size(), 1u);
  EXPECT_TRUE(exited.empty());
  (*trigger)["width"_key] = 10.0f;
  step_with_visitor_at(20, 0);
  EXPECT_EQ(exited.size(), 1u);
  zone->component_as<genie::pose_component>()->set_scale(5, 1);
  step_with_visitor_at(20, 0);
  EXPECT_EQ(entered.size(), 2u) << "the scale counts too";
}

TEST_F(TriggerShapeTest, ACrossingOrEmptyTriggerIsNeverEntered) {
  build();
  (*trigger)["shape"_key] = "Polygon"_key;
  (*trigger)["points"_key] = std::vector<float>{-20, -20, 20, 20, 20, -20, -20, 20};
  step_with_visitor_at(15, 0);
  (*trigger)["points"_key] = std::vector<float>{0, 0};
  step_with_visitor_at(0, 0);
  EXPECT_TRUE(entered.empty());
  (*trigger)["shape"_key] = "Box"_key;
  step_with_visitor_at(0, 0);
  EXPECT_EQ(entered.size(), 1u) << "works again";
}

TEST_F(TriggerShapeTest, AVerticalScenesTriggerStands) {
  build(/*vertical=*/true);
  (*trigger)["shape"_key] = "Polygon"_key;
  (*trigger)["points"_key] = std::vector<float>{-10, 0, 10, 0, 0, -30}; // 30 high
  visitor_pose->set_position(0, 0, 20);
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(entered.size(), 1u);
  visitor_pose->set_position(0, 0, -20);
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(exited.size(), 1u);
}

TEST_F(PhysicsManagerTest, TriggerBodyTracksOwningObjectsPoseAfterItMoves) {
  auto [sc, lyr] = make_scene();

  // Zone starts far away from the visitor -- no overlap yet.
  auto zone = make_object_with_pose("Zone", 1000.0f, 1000.0f);
  add_trigger(*zone);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});

  auto visitor = make_object_with_pose("Visitor", 0.0f, 0.0f);
  add_rigidbody(*visitor, "Static"_key);
  lyr->add_object("Visitor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visitor)});

  std::vector<bison::key_t> zone_saw;
  record_calls_on(*zone, "on_enter"_key, zone_saw);

  physics->debug_step(*sc, kFixedDt); // creates both bodies, far apart
  EXPECT_TRUE(zone_saw.empty());

  // Move the trigger's owning object on top of the visitor via the ordinary
  // scene-graph API (pose_component::set_position()), the same one a
  // script/animation system would use -- not any physics_manager-specific
  // API. If the trigger's dedicated Box2D body didn't re-sync from this new
  // world_transform() on the next sub-step, no overlap would ever be
  // detected.
  auto* zone_pose = dynamic_cast<genie::pose_component*>(zone->find_component("PoseComponent"_key));
  zone_pose->set_position(0.0f, 0.0f);

  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(zone_saw.size(), 1u);
}

TEST_F(PhysicsManagerTest, TriggerOverlapWithNoRegisteredMethodsStillPublishesEventWithoutThrowing) {
  auto [sc, lyr] = make_scene();

  auto zone = make_object_with_pose("Zone", 0.0f, 0.0f);
  add_trigger(*zone);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});

  auto visitor = make_object_with_pose("Visitor", 0.0f, 0.0f);
  add_rigidbody(*visitor, "Static"_key);
  lyr->add_object("Visitor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visitor)});

  bool saw_event = false;
  events->subscribe("trigger_enter"_key, [&](const genie::event&) { saw_event = true; });

  EXPECT_NO_THROW(physics->debug_step(*sc, kFixedDt));
  EXPECT_TRUE(saw_event);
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

TEST_F(PhysicsManagerTest, RemovingTheTriggerObjectBetweenTicksEvictsItWithNoCrash) {
  auto [sc, lyr] = make_scene();
  auto zone = make_object_with_pose("Zone", 0.0f, 0.0f);
  add_trigger(*zone);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});

  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_live_trigger_count(*sc), 1u);

  auto [sc2, empty_lyr] = make_scene();
  (void)empty_lyr;

  EXPECT_NO_THROW(physics->debug_step(*sc2, kFixedDt));
  EXPECT_EQ(physics->debug_live_trigger_count(*sc2), 0u);
}

// ── query_static_overlap() ───────────────────────────────────────────────────
// Milestone (e): particle_manager's "collide_with_geometry" bounce depends
// on this query. Bodies are created lazily on the first debug_step() for a
// scene (see PhysicsManagerTest's other tests), so every case here steps
// once before querying.

TEST_F(PhysicsManagerTest, QueryStaticOverlapFindsBodyNearItsPosition) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_rigidbody(*ground, "Static"_key); // Default 1x1 box (half-extents 0.5).
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  physics->debug_step(*sc, kFixedDt);

  genie::vec2 body_center{};
  EXPECT_TRUE(physics->query_static_overlap(*sc, {0.0f, 0.0f}, 1.0f, body_center));
  EXPECT_FLOAT_EQ(body_center.x, 0.0f);
  EXPECT_FLOAT_EQ(body_center.y, 0.0f);
}

TEST_F(PhysicsManagerTest, QueryStaticOverlapMissesBodyFarFromItsPosition) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_rigidbody(*ground, "Static"_key);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  physics->debug_step(*sc, kFixedDt);

  genie::vec2 body_center{};
  EXPECT_FALSE(physics->query_static_overlap(*sc, {1000.0f, 1000.0f}, 1.0f, body_center));
}

TEST_F(PhysicsManagerTest, QueryStaticOverlapOnUnknownSceneReturnsFalse) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  genie::vec2 body_center{};
  EXPECT_FALSE(physics->query_static_overlap(*sc, {0.0f, 0.0f}, 1.0f, body_center));
}

// ── Tilemap collision (spec/30_tilemaps step 11) ────────────────────────────

namespace {

std::shared_ptr<genie::tileset_asset> physics_tileset() {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {1, 1};
  auto add = [&](int32_t id, const char* collision, std::vector<float> heights = {}) {
    genie::tile_def t;
    t.id = id;
    t.image = "t";
    t.properties["collision"] = std::string{collision};
    if (!heights.empty())
      t.properties["ramp_heights"] = heights;
    def.tiles.push_back(t);
  };
  add(1, "Full");
  add(2, "RampLeft", {0.75f, 1.0f});
  add(3, "RampLeft", {0.5f, 0.75f});
  add(4, "RampLeft", {0.25f, 0.5f});
  add(5, "RampLeft", {0.0f, 0.25f});
  add(6, "None");
  add(7, "Full"); // for tests that need two kinds of them
  // Building 8: 3 x 2 cells, one level, open at its south-east corner.
  genie::tile_group house;
  house.id = 1;
  house.name = "house";
  house.kind = genie::tile_group_kind::Building;
  house.box = {3, 2, 1};
  house.solid = {"###", "##."};
  house.variants = {{8}};
  def.groups.push_back(house);
  genie::tile_def look;
  look.id = 8;
  look.group = 1;
  def.tiles.push_back(look);
  def.next_group_id = 2;
  def.next_tile_id = 9;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  return ts;
}

/// A tilemap with a floor row of Full tiles at y = 1 (top surface y = 1)
/// from x = -2 to 40.
std::shared_ptr<genie::tilemap_component> add_floor_map(genie::layer& lyr, std::shared_ptr<genie::object>& obj,
    std::shared_ptr<genie::tileset_asset> ts) {
  obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  std::vector<genie::tile_coord> cells;
  for (int32_t x = -2; x <= 40; ++x)
    cells.push_back({x, 1});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr.add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->use_assets(ts, nullptr);
  return map;
}

float position_x(genie::object& obj) {
  auto* pose = dynamic_cast<genie::pose_component*>(obj.find_component("PoseComponent"_key));
  return static_cast<genie::vec2>(genie::vec2_field_view((*pose)["position"_key])).x;
}

} // namespace

TEST_F(PhysicsManagerTest, BoxRestsOnTileFloor) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  add_floor_map(*lyr, map_obj, physics_tileset());
  auto box = make_object_with_pose("Box", 3.0f, -3.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 240; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(position_y(*box), 0.5f, 0.1f);  // resting on the floor at y = 1
  // The floor row is one rectangle per chunk (cells -2..40 span chunks -1..2).
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 4u);
}

TEST_F(PhysicsManagerTest, OffGridTileFloorCollidesAtItsSnappedCells) {
  // spec/56_scene_grid 3.4: a map 0.4 cells off the grid collides on it.
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  add_floor_map(*lyr, map_obj, physics_tileset());
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(0.3f, 0.4f);
  map_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto box = make_object_with_pose("Box", 3.0f, -3.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 240; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(position_y(*box), 0.5f, 0.1f); // the floor row stays at y = 1
}

// ── Tile sprites (spec/56_scene_grid step 5) ────────────────────────────────

namespace {

/// A TileSpriteComponent with the same floor row as add_floor_map(), on an
/// object posed at (@p x, @p y).
std::shared_ptr<genie::tile_sprite_component> add_floor_sprite(genie::layer& lyr, std::shared_ptr<genie::object>& obj,
    float x, float y) {
  obj = genie::object::create("Sprite");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto map = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  std::vector<genie::tile_coord> cells;
  for (int32_t cx = -2; cx <= 40; ++cx)
    cells.push_back({cx, 1});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  obj->set_component("TileSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr.add_object("Sprite"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->use_assets(physics_tileset(), nullptr);
  return map;
}

} // namespace

TEST_F(PhysicsManagerTest, TileSpriteCollidesAtItsUnsnappedPose) {
  // Unlike a tilemap, a tile sprite does not snap: 0.4 off is 0.4 off.
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> sprite_obj;
  add_floor_sprite(*lyr, sprite_obj, 0.3f, 0.4f);
  auto box = make_object_with_pose("Box", 3.0f, -3.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 240; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(position_y(*box), 0.9f, 0.1f); // floor top at y = 1.4
}

TEST_F(PhysicsManagerTest, TileSpriteOnAMovingBodyCarriesItsCollision) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> sprite_obj;
  add_floor_sprite(*lyr, sprite_obj, 0.0f, 0.0f);
  auto rb = add_rigidbody(*sprite_obj, "Kinematic"_key);
  (*rb)["width"_key] = 0.1f;
  (*rb)["height"_key] = 0.1f;
  auto box = make_object_with_pose("Box", 3.0f, -3.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 120; ++i)
    physics->debug_step(*sc, kFixedDt);
  ASSERT_NEAR(position_y(*box), 0.5f, 0.1f);
  rb->set_linear_velocity(0.0f, 0.5f); // sink the floor along gravity
  for (int i = 0; i < 120; ++i)
    physics->debug_step(*sc, kFixedDt);
  const float floor_y = position_y(*sprite_obj);
  EXPECT_GT(floor_y, 0.5f);
  EXPECT_NEAR(position_y(*box), floor_y + 0.5f, 0.1f); // still on the floor
}

TEST_F(PhysicsManagerTest, CircleRollsDownRampWithoutStopping) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  auto map = add_floor_map(*lyr, map_obj, physics_tileset());
  // A gentle 4-cell ramp on the floor, high on the left, descending to x = 4.
  map->set_tiles({{0, 0}, {1, 0}, {2, 0}, {3, 0}}, {2, 3, 4, 5});
  auto ball = make_object_with_pose("Ball", 0.4f, -0.6f);
  auto rb = add_rigidbody(*ball, "Dynamic"_key);
  (*rb)["shape"_key] = "Circle"_key;
  (*rb)["radius"_key] = 0.3f;
  lyr->add_object("Ball"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ball)});
  for (int i = 0; i < 300; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_GT(position_x(*ball), 6.0f);              // rolled off the ramp and kept going
  EXPECT_NEAR(position_y(*ball), 0.7f, 0.1f);      // on the floor
  EXPECT_GT(rb->get_as<std::vector<float>>("velocity"_key, {0, 0})[0], 0.5f);
}

TEST_F(PhysicsManagerTest, RepaintRebuildsOnlyDirtyChunk) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  auto map = add_floor_map(*lyr, map_obj, physics_tileset());
  physics->debug_step(*sc, kFixedDt);
  size_t builds = physics->debug_tilemap_chunk_builds(*sc);
  EXPECT_EQ(builds, 4u);  // chunks x = -1..2 (cells -2..40)
  map->set_tiles({{5, 3}}, {1});
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_chunk_builds(*sc), builds + 1);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 5u);
}

// ── Sync memo (spec/59_main_loop_performance step 2) ───────────────────────

TEST_F(PhysicsManagerTest, UnchangedTilemapIsSkipped) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  add_floor_map(*lyr, map_obj, physics_tileset());
  physics->debug_step(*sc, kFixedDt);
  const size_t builds = physics->debug_tilemap_chunk_builds(*sc);
  const size_t skips = physics->debug_tilemap_skips(*sc);
  for (int i = 0; i < 5; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_skips(*sc), skips + 5);
  EXPECT_EQ(physics->debug_tilemap_chunk_builds(*sc), builds);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 4u);
}

TEST_F(PhysicsManagerTest, TileEditAndMoveDefeatTheSyncMemo) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  auto map = add_floor_map(*lyr, map_obj, physics_tileset());
  physics->debug_step(*sc, kFixedDt);
  const size_t skips = physics->debug_tilemap_skips(*sc);

  map->set_tiles({{5, 3}}, {1}); // a tile edit
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_skips(*sc), skips);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 5u);

  // A moved map: every chunk is rebuilt at its new place.
  const size_t builds = physics->debug_tilemap_chunk_builds(*sc);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(8.0f, 0.0f);
  map_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_skips(*sc), skips);
  EXPECT_GT(physics->debug_tilemap_chunk_builds(*sc), builds);
}

TEST_F(PhysicsManagerTest, TilesetEditRebuildsTilemap) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  auto ts = physics_tileset();
  add_floor_map(*lyr, map_obj, ts);
  physics->debug_step(*sc, kFixedDt);
  ASSERT_GT(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 0u);
  ts->set_property(false, 1, "collision", std::string{"None"});
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 0u);
}

TEST_F(PhysicsManagerTest, TilemapCollisionDisabled) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  auto map = add_floor_map(*lyr, map_obj, physics_tileset());
  (*map)["collision"_key] = false;
  auto box = make_object_with_pose("Box", 3.0f, -3.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 120; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_GT(position_y(*box), 2.0f);  // fell through
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 0u);
}

TEST_F(PhysicsManagerTest, TilemapCollisionEventNamesTilemap) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  add_floor_map(*lyr, map_obj, physics_tileset());
  auto box = make_object_with_pose("Box", 3.0f, -1.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  std::vector<genie::event> begin_events;
  events->subscribe("collision_begin"_key, [&](const genie::event& e) { begin_events.push_back(e); });
  for (int i = 0; i < 120 && begin_events.empty(); ++i)
    physics->debug_step(*sc, kFixedDt);
  bool saw = false;
  for (const auto& e : begin_events)
    saw = saw || (e.source_id.id == box->id().id && e.params &&
                     (*e.params)["other_id"_key].as<bison::key_t>().id == map_obj->id().id);
  EXPECT_TRUE(saw);
}

// ── ray casting ──────────────────────────────────────────────────────────────

TEST_F(PhysicsManagerTest, RayCastReturnsTheClosestHitWithPointNormalAndDistance) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> boxes[2];
  for (int i = 0; i < 2; ++i) {
    boxes[i] = make_object_with_pose("Box" + std::to_string(i), 10.0f + 10.0f * i, 0.0f);
    add_rigidbody(*boxes[i], "Static"_key); // 1x1
    lyr->add_object(bison::key_t{"Box" + std::to_string(i)}, dynamic_ptr{std::static_pointer_cast<dynamic>(boxes[i])});
  }
  EXPECT_FALSE(physics->ray_cast(*sc, {0.0f, 0.0f}, {50.0f, 0.0f})) << "no world before the first step";
  physics->debug_step(*sc, kFixedDt);

  auto hit = physics->ray_cast(*sc, {0.0f, 0.0f}, {50.0f, 0.0f});
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id.id, boxes[0]->id().id);
  EXPECT_NEAR(hit->point.x, 9.5f, 0.05f);
  EXPECT_NEAR(hit->normal.x, -1.0f, 0.01f);
  EXPECT_NEAR(hit->distance, 9.5f, 0.05f);

  genie::ray_cast_options skip;
  skip.ignore_object = boxes[0]->id();
  hit = physics->ray_cast(*sc, {0.0f, 0.0f}, {50.0f, 0.0f}, skip);
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id.id, boxes[1]->id().id);

  EXPECT_FALSE(physics->ray_cast(*sc, {0.0f, 0.0f}, {0.0f, 50.0f}));
  EXPECT_FALSE(physics->ray_cast(*sc, {0.0f, 0.0f}, {0.0f, 0.0f}));
  hit = physics->ray_cast(*sc, {10.0f, 0.0f}, {50.0f, 0.0f}); // starts inside Box0
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id.id, boxes[1]->id().id);

  physics->reset_worlds();
  EXPECT_FALSE(physics->ray_cast(*sc, {0.0f, 0.0f}, {50.0f, 0.0f}));
}

TEST_F(PhysicsManagerTest, RayCastSkipsTriggersUnlessAsked) {
  auto [sc, lyr] = make_scene();
  auto zone = make_object_with_pose("Zone", 10.0f, 0.0f);
  add_trigger(*zone, 2.0f, 2.0f);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});
  physics->debug_step(*sc, kFixedDt);

  EXPECT_FALSE(physics->ray_cast(*sc, {0.0f, 0.0f}, {50.0f, 0.0f}));
  genie::ray_cast_options options;
  options.include_triggers = true;
  auto hit = physics->ray_cast(*sc, {0.0f, 0.0f}, {50.0f, 0.0f}, options);
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id.id, zone->id().id);
}

TEST_F(PhysicsManagerTest, RayCastBisonMethodReportsHitAndMiss) {
  auto [sc, lyr] = make_scene();
  auto box = make_object_with_pose("Box", 10.0f, 0.0f);
  add_rigidbody(*box, "Static"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  physics->debug_step(*sc, kFixedDt);

  dynamic params;
  params["scene"_key] = dynamic_ptr{std::static_pointer_cast<dynamic>(sc)};
  params["from_x"_key] = 0.0f;
  params["from_y"_key] = 0.0f;
  params["to_x"_key] = 50.0f;
  params["to_y"_key] = 0.0f;
  dynamic result = physics->call("ray_cast"_key, params);
  EXPECT_TRUE(result.as<bool>("hit"_key));
  EXPECT_EQ(result.as<bison::key_t>("object_id"_key).id, box->id().id);
  EXPECT_NEAR(result.as<float>("distance"_key), 9.5f, 0.05f);

  params["ignore"_key] = dynamic_ptr{std::static_pointer_cast<dynamic>(box)};
  EXPECT_FALSE(physics->call("ray_cast"_key, params).as<bool>("hit"_key));
}

TEST_F(PhysicsManagerTest, RayCastHitsTilemapRampWithASlantedNormal) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  auto map = add_floor_map(*lyr, map_obj, physics_tileset());
  map->set_tiles({{0, 0}}, {2});
  physics->debug_step(*sc, kFixedDt);

  auto hit = physics->ray_cast(*sc, {0.5f, -3.0f}, {0.5f, 3.0f});
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id.id, map_obj->id().id);
  EXPECT_LT(hit->normal.y, -0.5f);
  EXPECT_GT(std::abs(hit->normal.x), 0.1f);
}

TEST_F(PhysicsManagerTest, MirroredTilemapCollidesWhereItIsDrawn) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj;
  auto map = add_floor_map(*lyr, map_obj, physics_tileset());
  // Mirrored around y = 0, the floor at y = 1..2 covers y = -2..-1.
  (*map)["flip_y"_key] = true;
  auto box = make_object_with_pose("Box", 3.0f, -5.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 240; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(position_y(*box), -2.5f, 0.1f);
}

// ── "Sprite" collider shape (spec/27_sprite_sorting/DESIGN.md section 3.7) ──

TEST_F(PhysicsManagerTest, SpriteShapeUsesTheImagesColliderOnTheMeshQuad) {
  static std::atomic<uint32_t> next_id{1000};
  auto sync_sess = std::make_shared<bdg::wish::sync_context>(
      std::in_place, std::make_unique<bdg::wish::context>(bison::key_t{next_id.fetch_add(1)}));
  const auto resource_dir = bdg::wish::context_wlock{*sync_sess}->resource_dir;
  auto assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
  genie::test::write_baked_atlas(resource_dir / "textures/crate.atlas", R"({"page_size": 64,
      "channels": {"albedo": 1}, "images": [{"name": "crate", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32,
      "collider": {"shape": "box", "values": [8, 16, 16, 16]}}]})");
  physics->set_asset_manager(assets);

  auto [sc, lyr] = make_scene();
  auto crate = make_object_with_pose("Crate", 100.0f, 200.0f);
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image("textures/crate.atlas#crate");
  (*mesh)["width"_key] = 32.0f;
  (*mesh)["height"_key] = 32.0f;
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 1.0f};
  crate->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto rb = add_rigidbody(*crate, "Static"_key);
  (*rb)["shape"_key] = "Sprite"_key;
  lyr->add_object("Crate"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(crate)});

  // The body waits for the atlas, then takes its collider: image pixels
  // [8, 24] x [16, 32] on a 32x32 quad whose feet are at (100, 200).
  std::optional<genie::ray_cast_hit> hit;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (!hit && std::chrono::steady_clock::now() < deadline) {
    physics->debug_step(*sc, kFixedDt);
    hit = physics->ray_cast(*sc, {0.0f, 192.0f}, {200.0f, 192.0f});
    if (!hit)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(hit) << "no Sprite-shaped body was built";
  EXPECT_NEAR(hit->point.x, 92.0f, 0.05f);
  hit = physics->ray_cast(*sc, {100.0f, 0.0f}, {100.0f, 300.0f});
  ASSERT_TRUE(hit);
  EXPECT_NEAR(hit->point.y, 184.0f, 0.05f);
}

// spec/64_directional_sprites/DESIGN.md section 4: the shape follows the
// facing, on the same body.
TEST_F(PhysicsManagerTest, SpriteShapeFollowsTheFacingKeepingTheMotion) {
  static std::atomic<uint32_t> next_id{3000};
  auto sync_sess = std::make_shared<bdg::wish::sync_context>(
      std::in_place, std::make_unique<bdg::wish::context>(bison::key_t{next_id.fetch_add(1)}));
  const auto resource_dir = bdg::wish::context_wlock{*sync_sess}->resource_dir;
  auto assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
  genie::test::write_baked_atlas(resource_dir / "textures/car.atlas", R"({"page_size": 64,
      "channels": {"albedo": 1}, "images": [
      {"name": "car-right", "page": 0, "x": 0, "y": 0, "w": 32, "h": 16,
       "collider": {"shape": "box", "values": [0, 0, 32, 16]}},
      {"name": "car-down", "page": 0, "x": 32, "y": 0, "w": 16, "h": 32,
       "collider": {"shape": "circle", "values": [8, 16, 8]}}]})");
  physics->set_asset_manager(assets);

  auto [sc, lyr] = make_scene();
  auto car = make_object_with_pose("Car", 100.0f, 200.0f);
  auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  sprite->set_image("textures/car.atlas#car");
  (*sprite)["size_mode"_key] = "Manual"_key; // the shapes are fitted to the size
  (*sprite)["width"_key] = 32.0f;
  (*sprite)["height"_key] = 32.0f;
  car->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  auto rb = add_rigidbody(*car, "Dynamic"_key);
  (*rb)["shape"_key] = "Sprite"_key;
  (*rb)["gravity_scale"_key] = 0.0f;
  lyr->add_object("Car"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(car)});

  // The left edge of the shape around the car, relative to it, on a ray
  // above the middle.
  const auto left_edge = [&]() -> std::optional<float> {
    const genie::vec3 p = car->pose()->position();
    const auto hit = physics->ray_cast(*sc, {p.x - 50.0f, p.y - 5.0f}, {p.x + 50.0f, p.y - 5.0f});
    return hit ? std::optional<float>(hit->point.x - p.x) : std::nullopt;
  };
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  std::optional<float> edge;
  while (!edge && std::chrono::steady_clock::now() < deadline) {
    physics->debug_step(*sc, kFixedDt);
    edge = left_edge();
    if (!edge)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(edge) << "no Sprite-shaped body was built";
  // Radius 8 on 16x32 pixels stretched to 32x32: 12, cut 5 above the middle.
  EXPECT_NEAR(*edge, -std::sqrt(12.0f * 12.0f - 5.0f * 5.0f), 0.1f) << "facing south: the circle";

  rb->set_linear_velocity(60.0f, 0.0f);
  physics->debug_step(*sc, kFixedDt);
  const float before = car->pose()->position().x;
  car->pose()->set_facing(genie::facing::east);
  physics->debug_step(*sc, kFixedDt);
  edge = left_edge();
  ASSERT_TRUE(edge);
  EXPECT_NEAR(*edge, -16.0f, 0.1f) << "facing east: the box";
  EXPECT_NEAR(car->pose()->position().x - before, 60.0f * kFixedDt, 0.05f);
  EXPECT_FALSE(physics->ray_cast(*sc, {0.0f, 230.0f}, {300.0f, 230.0f})) << "nothing left behind";
}

// The physics overlay and the nav bake read the same shape the body gets.
TEST_F(PhysicsManagerTest, RigidbodyColliderReportsTheSpriteShapeAndItsOffset) {
  static std::atomic<uint32_t> next_id{2000};
  auto sync_sess = std::make_shared<bdg::wish::sync_context>(
      std::in_place, std::make_unique<bdg::wish::context>(bison::key_t{next_id.fetch_add(1)}));
  const auto resource_dir = bdg::wish::context_wlock{*sync_sess}->resource_dir;
  auto assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
  genie::test::write_baked_atlas(resource_dir / "textures/ball.atlas", R"({"page_size": 64,
      "channels": {"albedo": 1}, "images": [
      {"name": "ball", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32,
       "collider": {"shape": "circle", "values": [16, 16, 8]}},
      {"name": "bare", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32}]})");

  auto obj = make_object_with_pose("Ball", 0.0f, 0.0f);
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image("textures/ball.atlas#ball");
  (*mesh)["width"_key] = 64.0f;
  (*mesh)["height"_key] = 64.0f;
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 1.0f};
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto rb = add_rigidbody(*obj, "Static"_key);
  (*rb)["shape"_key] = "Sprite"_key;
  (*rb)["width"_key] = 10.0f;
  (*rb)["height"_key] = 20.0f;
  (*rb)["offset"_key] = std::vector<float>{3.0f, 0.0f};

  genie::body_collider collider = genie::rigidbody_collider(*obj, *rb, assets.get());
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (collider.pending && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    collider = genie::rigidbody_collider(*obj, *rb, assets.get());
  }
  ASSERT_FALSE(collider.pending);
  EXPECT_TRUE(collider.circle);
  EXPECT_NEAR(collider.centre.x, 3.0f, 1e-4f);
  EXPECT_NEAR(collider.centre.y, -32.0f, 1e-4f);
  EXPECT_NEAR(collider.radius, 16.0f, 1e-4f);

  // An image without a collider gives the "width"/"height" box.
  mesh->set_image("textures/ball.atlas#bare");
  collider = genie::rigidbody_collider(*obj, *rb, assets.get());
  EXPECT_FALSE(collider.circle);
  EXPECT_FLOAT_EQ(collider.half.x, 5.0f);
  EXPECT_FLOAT_EQ(collider.half.y, 10.0f);
  EXPECT_FLOAT_EQ(collider.centre.x, 3.0f);
}

// An atlas may finish loading at any moment, on another thread: the collider
// is pending until then and never the box of an image without one.
TEST_F(PhysicsManagerTest, ALoadingAtlasNeverGivesTheBox) {
  auto sync_sess = std::make_shared<bdg::wish::sync_context>(
      std::in_place, std::make_unique<bdg::wish::context>(bison::key_t{2900}));
  const auto resource_dir = bdg::wish::context_wlock{*sync_sess}->resource_dir;
  auto assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
  for (int i = 0; i < 60; ++i) {
    const std::string atlas = "textures/ball" + std::to_string(i) + ".atlas";
    genie::test::write_baked_atlas(resource_dir / atlas, R"({"page_size": 64,
        "channels": {"albedo": 1}, "images": [
        {"name": "ball", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32,
         "collider": {"shape": "circle", "values": [16, 16, 8]}}]})");
    auto obj = make_object_with_pose("Ball", 0.0f, 0.0f);
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    mesh->set_image(atlas + "#ball");
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    auto rb = add_rigidbody(*obj, "Static"_key);
    (*rb)["shape"_key] = "Sprite"_key;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    genie::body_collider collider;
    do {
      collider = genie::rigidbody_collider(*obj, *rb, assets.get());
    } while (collider.pending && std::chrono::steady_clock::now() < deadline);
    ASSERT_FALSE(collider.pending) << atlas;
    ASSERT_TRUE(collider.circle) << atlas;
  }
}

TEST_F(PhysicsManagerTest, ThinTileWallStopsABody) {
  auto [sc, lyr] = make_scene();
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["wall_thickness"_key] = 0.2f;
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 8; ++x)
    cells.push_back({x, 0});
  // X walls on the line y = 1, the only tiles of the map.
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, 0});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);
  auto box = make_object_with_pose("Box", 3.0f, -3.0f);
  add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 180; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 1u);
  EXPECT_LT(position_y(*box), 1.0f); // resting on the strip
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 0), std::nullopt, {genie::tile_face::south, 0});
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 0u);
}

// -- Vertical-plane physics (spec/55_side_view/DESIGN.md section 3.4) --------

TEST_F(PhysicsManagerTest, VerticalSceneDropsBodiesOntoAFacingFaceOfTheirRow) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 10.0f;
  (*sc)["cell_size"_key] = 1.0f;
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 8; ++x)
    cells.push_back({x, 0}); // depth row 0
  // Ground one level below the floor: it spans heights -1 to 0.
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, -1});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);

  const auto make = [&](const char* name, float x, float depth) {
    auto box = make_object_with_pose(name, x, depth);
    add_rigidbody(*box, "Dynamic"_key);
    auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
    pose->set_z(3.0f);
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
    return box;
  };
  auto on_row = make("OnRow", 3.0f, 0.5f);
  auto off_row = make("OffRow", 5.0f, 2.5f);
  for (int i = 0; i < 180; ++i)
    physics->debug_step(*sc, kFixedDt);

  const auto* on = dynamic_cast<genie::pose_component*>(on_row->find_component("PoseComponent"_key));
  const auto* off = dynamic_cast<genie::pose_component*>(off_row->find_component("PoseComponent"_key));
  EXPECT_NEAR(on->z(), 0.5f, 0.1f); // half the box above the ground's top
  EXPECT_NEAR(on->position().y, 0.5f, 1e-4f); // it did not move in depth
  EXPECT_LT(off->z(), -3.0f);         // another row: nothing to land on
}

TEST_F(PhysicsManagerTest, VerticalSceneCollidesAFlatMapByDepthRow) {
  // A map of floors only is the ground of its depth rows
  // (spec/57_one_tilemap_model/DESIGN.md section 3.3).
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 10.0f;
  (*sc)["cell_size"_key] = 1.0f;
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 8; ++x)
    cells.push_back({x, 0}); // depth row 0
  (*map)["wall_thickness"_key] = 0.2f;
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  ASSERT_FALSE(map->has_structure());
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);

  const auto make = [&](const char* name, float x, float depth) {
    auto box = make_object_with_pose(name, x, depth);
    add_rigidbody(*box, "Dynamic"_key);
    auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
    pose->set_z(3.0f);
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
    return box;
  };
  auto on_row = make("OnRow", 3.0f, 0.5f);
  auto off_row = make("OffRow", 5.0f, 2.5f);
  for (int i = 0; i < 180; ++i)
    physics->debug_step(*sc, kFixedDt);

  const auto* on = dynamic_cast<genie::pose_component*>(on_row->find_component("PoseComponent"_key));
  const auto* off = dynamic_cast<genie::pose_component*>(off_row->find_component("PoseComponent"_key));
  EXPECT_NEAR(on->z(), 0.5f, 0.02f); // resting on its row's floor at height 0
  EXPECT_LT(off->z(), -3.0f); // another row: nothing to land on
}

TEST_F(PhysicsManagerTest, OneWayPlatformLetsABodyJumpUpAndLandOnIt) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 10.0f;
  (*sc)["cell_size"_key] = 1.0f;
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["wall_thickness"_key] = 0.2f;
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 8; ++x)
    cells.push_back({x, 0});
  // A platform at height 3, and the ground below the floor to start from.
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::floor, 3});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, -1});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  auto tileset = physics_tileset();
  tileset->set_property(false, 1, "one_way", genie::tile_property_value{true});
  map->use_assets(tileset, nullptr);

  auto box = make_object_with_pose("Box", 3.0f, 0.5f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_z(0.6f);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  physics->debug_step(*sc, kFixedDt);
  rb->set_linear_velocity(0.0f, -10.0f); // up
  for (int i = 0; i < 300; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(pose->z(), 3.5f, 0.02f); // resting on the platform
}

TEST_F(PhysicsManagerTest, OneWayFrontFacesArePlatformsAlongTheTopOfTheirCell) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 10.0f;
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["wall_thickness"_key] = 0.2f;
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 8; ++x)
    cells.push_back({x, 0});
  // Painted as a side-scroller is: the plank's cell spans heights 2 to 3.
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, 2});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  auto tileset = physics_tileset();
  tileset->set_property(false, 1, "one_way", genie::tile_property_value{true});
  map->use_assets(tileset, nullptr);

  auto box = make_object_with_pose("Box", 3.0f, 0.5f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_z(1.0f);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 1u); // no seams
  rb->set_linear_velocity(0.0f, -9.0f); // up, from below
  for (int i = 0; i < 300; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(pose->z(), 3.5f, 0.02f);
}

TEST_F(PhysicsManagerTest, ABodyWalksFromBlocksOntoAPlankAndBackWithoutCatching) {
  // In pixels, where a body at rest sinks in by more of the solver's slop.
  physics->set_units_per_meter(16.0f);
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["cell_size"_key] = 16.0f;
  (*sc)["gravity"_key] = 600.0f;
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  // Ground with a plank in the columns 3 to 5, whose top is in line with it.
  for (int32_t x = -3; x < 12; ++x)
    map->set_tiles({{x, 0}}, {x < 3 || x > 5 ? 1 : 7}, std::nullopt, {genie::tile_face::south, 0});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  auto tileset = physics_tileset();
  tileset->set_property(false, 7, "one_way", genie::tile_property_value{true});
  map->use_assets(tileset, nullptr);

  auto box = make_object_with_pose("Box", 24.0f, 8.0f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  (*rb)["width"_key] = 16.0f;
  (*rb)["height"_key] = 26.0f;
  (*rb)["friction"_key] = 0.0f;
  (*rb)["fixed_rotation"_key] = true;
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_z(40.0f); // drops onto the ground, as a hero lands
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (const float way : {1.0f, -1.0f}) {
    // As a script does, once in four steps: a little faster than it is now. A
    // body that loses its speed at a seam never gets over it.
    for (int i = 0; i < 300; ++i) {
      const genie::vec2 v = velocity_of(*rb);
      if (i % 4 == 0)
        rb->set_linear_velocity(std::clamp(v.x + way * 20.0f, -120.0f, 120.0f), v.y);
      physics->debug_step(*sc, 1.0f / 240.0f);
    }
    if (way > 0.0f)
      EXPECT_GT(pose->position().x, 104.0f); // on the blocks behind the plank
    else
      EXPECT_LT(pose->position().x, 40.0f); // and back on those before it
    EXPECT_NEAR(pose->z(), 29.0f, 1.0f);
  }
}

TEST_F(PhysicsManagerTest, AOneWayPlatformDoesNotPushSideways) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 1.0f; // slowly past the plank's end, as at the top of a jump
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["wall_thickness"_key] = 0.25f;
  map->set_tiles({{3, 0}, {4, 0}}, {1, 1}, std::nullopt, {genie::tile_face::south, 4});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  auto tileset = physics_tileset();
  tileset->set_property(false, 1, "one_way", genie::tile_property_value{true});
  map->use_assets(tileset, nullptr);

  // Its feet are a little under the plank's top, at height 5.
  auto box = make_object_with_pose("Box", 2.4f, 0.5f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  (*rb)["friction"_key] = 0.0f;
  (*rb)["fixed_rotation"_key] = true;
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_z(5.4f);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  physics->debug_step(*sc, kFixedDt);
  for (int i = 0; i < 60; ++i) {
    rb->set_linear_velocity(4.0f, velocity_of(*rb).y);
    physics->debug_step(*sc, kFixedDt);
  }
  EXPECT_GT(pose->position().x, 5.0f);
}

TEST_F(PhysicsManagerTest, ACastStaysInTheDepthRowOfItsCaster) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  const auto place = [&, lyr = lyr](const char* name, float depth, float height) {
    auto obj = make_object_with_pose(name, 0.5f, depth);
    dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key))->set_z(height);
    add_rigidbody(*obj, "Static"_key);
    lyr->add_object(obj->id(), dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return obj;
  };
  auto hero = place("Hero", 0.5f, 9.0f);
  auto scenery = place("Scenery", -2.5f, 6.0f); // behind the hero, in a row of its own
  auto ground = place("Ground", 0.5f, 2.0f);
  physics->debug_step(*sc, kFixedDt);

  genie::ray_cast_options options;
  const genie::vec2 from{0.5f, -9.0f}, to{0.5f, 0.0f};
  auto hit = physics->ray_cast(*sc, from, to, options);
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id, scenery->id()) << "without a caster, every row";
  options.ignore_object = hero->id();
  hit = physics->ray_cast(*sc, from, to, options);
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id, ground->id());
  auto circle = physics->circle_cast(*sc, from, to, 0.25f, options);
  ASSERT_TRUE(circle);
  EXPECT_EQ(circle->object_id, ground->id());
  options.all_slices = true;
  hit = physics->ray_cast(*sc, from, to, options);
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id, scenery->id());
  options.all_slices = false;
  options.slice = -3; // named: the caster's own does not matter
  hit = physics->ray_cast(*sc, from, to, options);
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id, scenery->id());
}

TEST_F(PhysicsManagerTest, GravityThatComesBackWakesASleepingBody) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  auto box = make_object_with_pose("Box", 0.5f, 0.5f);
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_z(5.0f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  (*rb)["gravity_scale"_key] = 0.0f;
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 120; ++i) // long enough to fall asleep
    physics->debug_step(*sc, kFixedDt);
  ASSERT_FLOAT_EQ(pose->z(), 5.0f);
  (*rb)["gravity_scale"_key] = 1.0f;
  for (int i = 0; i < 30; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_LT(pose->z(), 4.5f);
}

TEST_F(PhysicsManagerTest, ABodyPushedAgainstAWallSlidesPastTheSeamsOfItsTiles) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 1.0f; // slowly past the seam, as at the top of a jump
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["wall_thickness"_key] = 0.2f;
  // A wall with a floor face in the line of its side, whose top the body
  // overlaps by the solver's slop as it is pushed against the wall.
  for (int32_t level = 0; level < 8; ++level)
    map->set_tiles({{4, 0}}, {1}, std::nullopt, {genie::tile_face::south, level});
  map->set_tiles({{4, 0}, {5, 0}}, {1, 1}, std::nullopt, {genie::tile_face::floor, 4});
  // The ground, in two rows of tiles.
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 8; ++x)
    cells.push_back({x, 0});
  for (int32_t level : {-1, -2})
    map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, level});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);

  auto box = make_object_with_pose("Box", 3.4f, 0.5f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  (*rb)["friction"_key] = 0.0f;
  (*rb)["fixed_rotation"_key] = true;
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_z(4.6f);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 300; ++i) {
    rb->set_linear_velocity(4.0f, velocity_of(*rb).y);
    physics->debug_step(*sc, kFixedDt);
  }
  EXPECT_NEAR(pose->z(), 0.5f, 0.02f); // slid down to the ground, and rests on it
  EXPECT_NEAR(pose->position().x, 3.5f, 0.02f);
  for (int i = 0; i < 60; ++i) {
    rb->set_linear_velocity(-2.0f, velocity_of(*rb).y);
    physics->debug_step(*sc, kFixedDt);
  }
  EXPECT_NEAR(pose->z(), 0.5f, 0.02f);
  EXPECT_NEAR(pose->position().x, 1.5f, 0.05f); // no tile of the ground caught it
}

TEST_F(PhysicsManagerTest, VerticalSceneFallsWithTheScenesGravity) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 600.0f;
  auto box = make_object_with_pose("Box", 0.0f, 0.5f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  lyr->add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  const auto falling = [&] { return static_cast<genie::vec2>(genie::vec2_field_view((*rb)["velocity"_key])).y; };
  for (int i = 0; i < 30; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(falling(), 300.0f, 1.0f);
  (*sc)["gravity"_key] = 0.0f; // changed while it plays
  for (int i = 0; i < 30; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(falling(), 300.0f, 1.0f);
}

TEST_F(PhysicsManagerTest, UnitsPerMeterRaiseTheSpeedLimitAndKeepLandingsFirm) {
  // How long boxes 16 units tall, dropped from about 30 units, stay sunk in
  // the ground by more than a quarter unit, and how fast one can be thrown.
  const auto measure = [&](float units) {
    auto manager = genie::physics_manager::instantiate(events);
    manager->set_units_per_meter(units);
    auto [sc, lyr] = make_scene();
    (*sc)["cell_size"_key] = 16.0f;
    (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
    (*sc)["gravity"_key] = 600.0f;
    auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
    auto ground_rb = add_rigidbody(*ground, "Static"_key);
    (*ground_rb)["width"_key] = 1000.0f;
    (*ground_rb)["height"_key] = 16.0f;
    lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
    std::vector<std::shared_ptr<genie::object>> boxes;
    for (int i = 0; i < 8; ++i) {
      const std::string name = "Box" + std::to_string(i);
      auto box = make_object_with_pose(name, 40.0f * static_cast<float>(i), 0.0f);
      auto rb = add_rigidbody(*box, "Dynamic"_key);
      (*rb)["width"_key] = 12.0f;
      (*rb)["height"_key] = 16.0f;
      box->pose()->set_z(44.0f + 0.5f * static_cast<float>(i));
      lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
      boxes.push_back(box);
    }
    std::vector<int> sunk(boxes.size(), 0);
    for (int i = 0; i < 90; ++i) {
      manager->debug_step(*sc, kFixedDt);
      for (size_t n = 0; n < boxes.size(); ++n)
        sunk[n] += boxes[n]->pose()->z() < 15.75f;
    }
    auto* rb = dynamic_cast<genie::rigidbody_component*>(boxes[0]->find_component("RigidbodyComponent"_key));
    rb->set_linear_velocity(0.0f, -1000.0f);
    manager->debug_step(*sc, kFixedDt);
    const float speed = -static_cast<genie::vec2>(genie::vec2_field_view((*rb)["velocity"_key])).y;
    return std::pair{*std::max_element(sunk.begin(), sunk.end()), speed};
  };
  const auto [steps_in_metres, speed_in_metres] = measure(1.0f);
  const auto [steps, speed] = measure(16.0f);
  measure(1.0f); // Box2D keeps it for the process: back to the default
  EXPECT_GT(steps_in_metres, 20);
  EXPECT_LE(steps, 4);
  EXPECT_LE(speed_in_metres, 400.0f);
  EXPECT_NEAR(speed, 990.0f, 5.0f);
}

TEST_F(PhysicsManagerTest, VerticalSceneBodyJumpsAcrossAGap) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 10.0f;
  (*sc)["cell_size"_key] = 1.0f;
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  // Ground spanning heights -1 to 0, with a gap from x = 4 to x = 7.
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 14; ++x)
    if (x < 4 || x >= 7)
      cells.push_back({x, 0});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, -1});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);

  auto box = make_object_with_pose("Runner", 1.0f, 0.5f);
  auto rb = add_rigidbody(*box, "Dynamic"_key);
  (*rb)["width"_key] = 0.8f;
  (*rb)["height"_key] = 0.8f;
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_z(0.45f);
  lyr->add_object("Runner"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  for (int i = 0; i < 30; ++i)
    physics->debug_step(*sc, kFixedDt);
  // About 1.4 s in the air under gravity 10: 7 units across at 5 per second.
  rb->set_linear_velocity(5.0f, -7.0f);
  float highest = 0.0f;
  for (int i = 0; i < 84; ++i) {
    physics->debug_step(*sc, kFixedDt);
    highest = std::max(highest, pose->z());
  }
  EXPECT_GT(highest, 2.0f);              // it rose along the height axis
  EXPECT_GT(pose->position().x, 7.0f);   // past the gap
  EXPECT_NEAR(pose->z(), 0.4f, 0.1f); // standing on the far ground
  EXPECT_NEAR(pose->position().y, 0.5f, 1e-4f); // never in depth
}

// -- One world per level (spec/54_tilemap_levels/DESIGN.md section 3.4) -------

namespace {

/// A volume scene in the floor plane, one world unit per level and cell:
/// a level-1 platform over cells x 6..9, y 0..4, reached by a ramp rising
/// east over cells x 3..5 of row y 2. Floors and ramps do not collide.
struct level_scene {
  genie::scene_ptr sc;
  std::shared_ptr<genie::layer> lyr;
  std::shared_ptr<genie::tilemap_component> map;
};

level_scene make_level_scene() {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  (*sc)["cell_size"_key] = 1.0f;
  auto map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["wall_thickness"_key] = 0.2f;
  std::vector<genie::tile_coord> platform;
  for (int32_t y = 0; y <= 4; ++y)
    for (int32_t x = 6; x <= 9; ++x)
      platform.push_back({x, y});
  map->set_tiles(platform, std::vector<int32_t>(platform.size(), 6), std::nullopt, {genie::tile_face::floor, 1});
  map->set_tiles({{3, 2}, {4, 2}, {5, 2}}, {6, 6, 6}, std::nullopt, {genie::tile_face::ramp_east, 0});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);
  return {sc, lyr, map};
}

genie::pose_component& pose_of(genie::object& obj) {
  return *dynamic_cast<genie::pose_component*>(obj.find_component("PoseComponent"_key));
}

void add_floor_agent(genie::object& obj) {
  obj.set_component("FloorAgentComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<genie::floor_agent_component>("genie"_key, "FloorAgentComponent"_key))});
}

} // namespace

TEST_F(PhysicsManagerTest, BodiesOnDifferentLevelsPassThroughEachOther) {
  auto s = make_level_scene();
  const auto make = [&](const char* name, float x, float elevation, bison::key_t type) {
    auto obj = make_object_with_pose(name, x, 10.0f);
    auto rb = add_rigidbody(*obj, type);
    (*rb)["gravity_scale"_key] = 0.0f;
    pose_of(*obj).set_z(elevation);
    s.lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return std::pair{obj, rb};
  };
  auto [wall, wall_rb] = make("Wall", 5.0f, 0.0f, "Static"_key);
  (*wall_rb)["height"_key] = 4.0f;
  auto [low, low_rb] = make("Low", 1.0f, 0.0f, "Dynamic"_key);
  auto [high, high_rb] = make("High", 1.0f, 1.0f, "Dynamic"_key);
  physics->debug_step(*s.sc, kFixedDt);
  low_rb->set_linear_velocity(4.0f, 0.0f);
  high_rb->set_linear_velocity(4.0f, 0.0f);
  for (int i = 0; i < 120; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  EXPECT_LT(position_x(*low), 4.5f);  // stopped by the wall of its level
  EXPECT_GT(position_x(*high), 7.0f); // level 1 has no wall there

  genie::ray_cast_options on_level;
  on_level.slice = 1;
  EXPECT_FALSE(physics->ray_cast(*s.sc, {0.0f, 10.0f}, {6.0f, 10.0f}, on_level));
  on_level.slice = 0;
  EXPECT_TRUE(physics->ray_cast(*s.sc, {0.0f, 10.0f}, {6.0f, 10.0f}, on_level));
  EXPECT_TRUE(physics->ray_cast(*s.sc, {0.0f, 10.0f}, {6.0f, 10.0f})); // every level
}

TEST_F(PhysicsManagerTest, APolygonTriggerNoticesItsOwnLevelOnly) {
  auto s = make_level_scene();
  const auto make = [&](const char* name, float elevation) {
    auto obj = make_object_with_pose(name, 0.0f, 10.0f);
    pose_of(*obj).set_z(elevation);
    s.lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return obj;
  };
  auto zone = make("Zone", 1.0f);
  auto trigger = add_trigger(*zone);
  (*trigger)["shape"_key] = "Polygon"_key;
  (*trigger)["points"_key] = std::vector<float>{-2, -2, 2, -2, 0, 2};
  auto low = make("Low", 0.0f);
  add_rigidbody(*low, "Kinematic"_key);
  std::vector<bison::key_t> entered;
  record_calls_on(*zone, "on_enter"_key, entered);
  physics->debug_step(*s.sc, kFixedDt);
  EXPECT_TRUE(entered.empty()) << "below it";
  auto high = make("High", 1.0f);
  add_rigidbody(*high, "Kinematic"_key);
  physics->debug_step(*s.sc, kFixedDt);
  EXPECT_EQ(entered.size(), 1u);
}

TEST_F(PhysicsManagerTest, AFloorAgentWalksUpARampIntoTheUpperLevelsWorldAndBack) {
  auto s = make_level_scene();
  // A pillar on level 0 under the platform: only a level-0 body hits it.
  auto pillar = make_object_with_pose("Pillar", 8.0f, 2.5f);
  add_rigidbody(*pillar, "Static"_key);
  s.lyr->add_object("Pillar"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pillar)});
  auto agent = make_object_with_pose("Agent", 1.5f, 2.5f);
  auto rb = add_rigidbody(*agent, "Dynamic"_key);
  (*rb)["gravity_scale"_key] = 0.0f;
  (*rb)["width"_key] = 0.4f;
  (*rb)["height"_key] = 0.4f;
  add_floor_agent(*agent);
  s.lyr->add_object("Agent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(agent)});
  std::vector<int32_t> levels;
  events->subscribe("level_changed"_key, [&](const genie::event& e) {
    if (e.source_id.id == agent->id().id && e.params)
      levels.push_back((*e.params)["value"_key].as<int32_t>());
  });

  physics->debug_step(*s.sc, kFixedDt);
  rb->set_linear_velocity(2.0f, 0.0f);
  float midway = -1.0f;
  for (int i = 0; i < 240 && position_x(*agent) < 8.5f; ++i) {
    physics->debug_step(*s.sc, kFixedDt);
    if (midway < 0.0f && position_x(*agent) >= 4.5f)
      midway = pose_of(*agent).z();
  }
  EXPECT_NEAR(midway, 0.5f, 0.05f) << "halfway up the ramp";
  EXPECT_GE(position_x(*agent), 8.5f) << "passed over the level-0 pillar";
  EXPECT_FLOAT_EQ(pose_of(*agent).z(), 1.0f);
  EXPECT_EQ(levels, std::vector<int32_t>{1});

  rb->set_linear_velocity(-2.0f, 0.0f);
  for (int i = 0; i < 300 && position_x(*agent) > 1.5f; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  EXPECT_LE(position_x(*agent), 1.5f);
  EXPECT_FLOAT_EQ(pose_of(*agent).z(), 0.0f);
  EXPECT_EQ(levels, (std::vector<int32_t>{1, 0}));
}

TEST_F(PhysicsManagerTest, AFloorAgentWalksOntoLowBlocksAndIsStoppedByHighOnes) {
  // Along x from 3: a quarter slab, a wedge rising east, a cube; at x 9 a cube
  // on the ground (spec/71_block_shapes DESIGN 6.1). No tile and no tileset.
  const auto run = [&](bool agent_walks, float y) {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    (*sc)["cell_size"_key] = 1.0f;
    auto map_obj = genie::object::create("Map");
    auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    const auto put = [&](std::vector<genie::tile_coord> cells, const char* shape, uint8_t turns = 0) {
      map->set_blocks(cells, 0, {*genie::parse_block_shape(shape), turns, false, {}, 1});
    };
    put({{3, 2}, {3, 6}}, "slab_low");
    put({{4, 2}}, "wedge", genie::ramp_turns_of(genie::tile_face::ramp_east));
    put({{5, 2}, {6, 2}, {9, 6}}, "cube");
    map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
    lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
    auto walker = make_object_with_pose("Walker", 1.5f, y);
    auto rb = add_rigidbody(*walker, "Dynamic"_key);
    (*rb)["gravity_scale"_key] = 0.0f;
    (*rb)["friction"_key] = 0.0f;
    (*rb)["width"_key] = 0.4f;
    (*rb)["height"_key] = 0.4f;
    if (agent_walks)
      add_floor_agent(*walker);
    lyr->add_object("Walker"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(walker)});
    physics->debug_step(*sc, kFixedDt);
    rb->set_linear_velocity(2.0f, 0.0f);
    for (int i = 0; i < 300 && position_x(*walker) < 6.5f + (y > 4.0f ? 5.0f : 0.0f); ++i)
      physics->debug_step(*sc, kFixedDt);
    return std::pair{position_x(*walker), pose_of(*walker).z()};
  };
  const auto [up, height] = run(true, 2.5f);
  EXPECT_GE(up, 6.5f);
  EXPECT_FLOAT_EQ(height, 1.0f) << "on the cube";
  const auto [blocked, low] = run(true, 6.5f);
  EXPECT_LT(blocked, 9.0f) << "a whole cube is no step";
  EXPECT_GT(blocked, 8.0f) << "but it walked over the slab";
  EXPECT_FLOAT_EQ(low, 0.0f);
  EXPECT_LT(run(false, 6.5f).first, 3.0f) << "a body without a floor agent meets every block";
}

TEST_F(PhysicsManagerTest, AFloorAgentOnARampCollidesWithBothLevels) {
  auto s = make_level_scene();
  // A body of level 1 over the ramp's upper half, and one of level 0 on the
  // ground: the climber meets the first, the second walks through.
  auto blocker = make_object_with_pose("Blocker", 5.2f, 2.5f);
  auto blocker_rb = add_rigidbody(*blocker, "Static"_key);
  (*blocker_rb)["width"_key] = 0.4f;
  (*blocker_rb)["height"_key] = 0.4f;
  pose_of(*blocker).set_z(1.0f);
  s.lyr->add_object("Blocker"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(blocker)});
  auto agent = make_object_with_pose("Agent", 1.5f, 2.5f);
  auto rb = add_rigidbody(*agent, "Dynamic"_key);
  (*rb)["gravity_scale"_key] = 0.0f;
  (*rb)["width"_key] = 0.4f;
  (*rb)["height"_key] = 0.4f;
  add_floor_agent(*agent);
  s.lyr->add_object("Agent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(agent)});

  physics->debug_step(*s.sc, kFixedDt);
  rb->set_linear_velocity(2.0f, 0.0f);
  for (int i = 0; i < 180; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  EXPECT_LT(position_x(*agent), 4.85f) << "stopped by the level-1 body while still on level 0";
  EXPECT_GT(position_x(*agent), 4.5f);
  EXPECT_GT(pose_of(*agent).z(), 0.3f) << "climbing the ramp";
  EXPECT_LT(pose_of(*agent).z(), 1.0f);

  // Back down off the ramp's low end: on the ground of level 0 again.
  rb->set_linear_velocity(-2.0f, 0.0f);
  for (int i = 0; i < 120 && position_x(*agent) > 2.0f; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  EXPECT_LE(position_x(*agent), 2.0f);
  EXPECT_FLOAT_EQ(pose_of(*agent).z(), 0.0f);
  EXPECT_EQ(s.sc->slice_of(*agent), 0);
}

TEST_F(PhysicsManagerTest, ARampIsSolidOnBothLevelsForABodyWithoutAFloorAgent) {
  auto s = make_level_scene();
  const auto make = [&](const char* name, float x, float z) {
    auto obj = make_object_with_pose(name, x, 2.5f);
    auto rb = add_rigidbody(*obj, "Dynamic"_key);
    (*rb)["gravity_scale"_key] = 0.0f;
    (*rb)["width"_key] = 0.4f;
    (*rb)["height"_key] = 0.4f;
    pose_of(*obj).set_z(z);
    s.lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return std::pair{obj, rb};
  };
  // Into the ramp's low end on level 0, and its top end from level 1.
  auto [low, low_rb] = make("Low", 1.5f, 0.0f);
  auto [high, high_rb] = make("High", 8.5f, 1.0f);
  physics->debug_step(*s.sc, kFixedDt);
  low_rb->set_linear_velocity(2.0f, 0.0f);
  high_rb->set_linear_velocity(-2.0f, 0.0f);
  for (int i = 0; i < 180; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  EXPECT_LT(position_x(*low), 2.85f) << "stopped at the ramp's low end";
  EXPECT_GT(position_x(*high), 6.15f) << "stopped at the ramp's top end";
  EXPECT_FLOAT_EQ(pose_of(*low).z(), 0.0f);
  EXPECT_FLOAT_EQ(pose_of(*high).z(), 1.0f);
}

TEST_F(PhysicsManagerTest, RampSideGuardsStopABodyAndAFloorAgentDropsOffALedge) {
  auto s = make_level_scene();
  // Walks north into the ramp's south side on level 0.
  auto walker = make_object_with_pose("Walker", 4.5f, 4.5f);
  auto walker_rb = add_rigidbody(*walker, "Dynamic"_key);
  (*walker_rb)["gravity_scale"_key] = 0.0f;
  (*walker_rb)["width"_key] = 0.4f;
  (*walker_rb)["height"_key] = 0.4f;
  add_floor_agent(*walker);
  s.lyr->add_object("Walker"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(walker)});
  // Walks south off the platform's edge (y = 5) on level 1.
  auto faller = make_object_with_pose("Faller", 8.5f, 3.5f);
  auto faller_rb = add_rigidbody(*faller, "Dynamic"_key);
  (*faller_rb)["gravity_scale"_key] = 0.0f;
  add_floor_agent(*faller);
  pose_of(*faller).set_z(1.0f);
  s.lyr->add_object("Faller"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(faller)});

  physics->debug_step(*s.sc, kFixedDt);
  walker_rb->set_linear_velocity(0.0f, -2.0f);
  faller_rb->set_linear_velocity(0.0f, 2.0f);
  for (int i = 0; i < 90; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  EXPECT_GT(position_y(*walker), 3.2f) << "the guard on the ramp's south side";
  EXPECT_FLOAT_EQ(pose_of(*walker).z(), 0.0f);
  EXPECT_GT(position_y(*faller), 5.5f);
  EXPECT_FLOAT_EQ(pose_of(*faller).z(), 0.0f) << "dropped to the ground";
}

TEST_F(PhysicsManagerTest, AFloorAgentFallsOffALedgeUnderTheScenesGravity) {
  auto s = make_level_scene();
  // 2 units/s^2: one level (1 unit) takes 1 s, 60 steps.
  (*s.sc)["gravity"_key] = 2.0f;
  auto faller = make_object_with_pose("Faller", 8.5f, 4.5f);
  auto rb = add_rigidbody(*faller, "Dynamic"_key);
  (*rb)["gravity_scale"_key] = 0.0f;
  (*rb)["width"_key] = 0.4f;
  (*rb)["height"_key] = 0.4f;
  add_floor_agent(*faller);
  pose_of(*faller).set_z(1.0f);
  s.lyr->add_object("Faller"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(faller)});
  int falls = 0;
  std::vector<float> landings;
  std::vector<int32_t> levels;
  events->subscribe("falling"_key, [&](const genie::event& e) {
    if (e.source_id.id == faller->id().id)
      ++falls;
  });
  events->subscribe("landed"_key, [&](const genie::event& e) {
    if (e.source_id.id == faller->id().id && e.params)
      landings.push_back((*e.params)["value"_key].as<float>());
  });
  events->subscribe("level_changed"_key, [&](const genie::event& e) {
    if (e.source_id.id == faller->id().id && e.params)
      levels.push_back((*e.params)["value"_key].as<int32_t>());
  });

  physics->debug_step(*s.sc, kFixedDt);
  rb->set_linear_velocity(0.0f, 2.0f); // off the platform's south edge (y = 5)
  for (int i = 0; i < 30 && position_y(*faller) < 5.3f; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  rb->set_linear_velocity(0.0f, 0.0f);
  physics->debug_step(*s.sc, kFixedDt);
  EXPECT_EQ(falls, 1);
  EXPECT_GT(pose_of(*faller).z(), 0.5f) << "still in the air, not dropped at once";
  EXPECT_LT(pose_of(*faller).z(), 1.0f);
  EXPECT_TRUE(landings.empty());

  for (int i = 0; i < 90; ++i)
    physics->debug_step(*s.sc, kFixedDt);
  EXPECT_FLOAT_EQ(pose_of(*faller).z(), 0.0f);
  EXPECT_EQ(falls, 1);
  ASSERT_EQ(landings.size(), 1u);
  EXPECT_NEAR(landings[0], 1.0f, 1e-4f);
  EXPECT_EQ(levels, std::vector<int32_t>{0});
}

TEST_F(PhysicsManagerTest, VerticalRowsAreSeparateWorldsAndAScriptCanMoveABodyToAnother) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = bison::key_t{"Vertical"};
  (*sc)["gravity"_key] = 10.0f;
  (*sc)["cell_size"_key] = 1.0f;
  std::shared_ptr<genie::object> map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  std::vector<genie::tile_coord> cells;
  for (int32_t x = 0; x < 8; ++x)
    cells.push_back({x, 0}); // ground in depth row 0 only
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, -1});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);

  // Row 64 once shared row 0's collision filter bit.
  auto far_row = make_object_with_pose("FarRow", 3.0f, 64.5f);
  add_rigidbody(*far_row, "Dynamic"_key);
  pose_of(*far_row).set_z(1.0f);
  lyr->add_object("FarRow"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(far_row)});
  for (int i = 0; i < 60; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_LT(pose_of(*far_row).z(), -1.0f) << "nothing to land on in row 64";

  // Moved into row 0 above the ground, it lands there.
  pose_of(*far_row).set_position(3.0f, 0.5f);
  pose_of(*far_row).set_z(2.0f);
  for (int i = 0; i < 120; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_NEAR(pose_of(*far_row).z(), 0.5f, 0.1f);
}

// ── Sync once per tick, move-event write-back (spec/59 step 3) ──────────────

namespace {

/// A box resting (eventually asleep) on wide static ground, in @p lyr.
std::shared_ptr<genie::object> add_box_on_ground(genie::layer& lyr, float box_y) {
  auto ground = genie::object::create("Ground");
  auto ground_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  ground_pose->set_position(0.0f, 10.0f);
  ground->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground_pose)});
  auto ground_rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*ground_rb)["body_type"_key] = "Static"_key;
  (*ground_rb)["width"_key] = 100.0f;
  (*ground_rb)["height"_key] = 20.0f;
  ground->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground_rb)});
  lyr.add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  auto box = genie::object::create("Box");
  auto box_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  box_pose->set_position(0.0f, box_y);
  box->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box_pose)});
  auto box_rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*box_rb)["body_type"_key] = "Dynamic"_key;
  box->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box_rb)});
  lyr.add_object("Box"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(box)});
  return box;
}

} // namespace

TEST_F(PhysicsManagerTest, SleepingBodyIsNoLongerWrittenBack) {
  auto [sc, lyr] = make_scene();
  auto box = add_box_on_ground(*lyr, -0.5f);
  for (int i = 0; i < 600; ++i) // Box2D's sleep time is 0.5 s at rest
    physics->debug_step(*sc, kFixedDt);
  const size_t written = physics->debug_bodies_written(*sc);
  ASSERT_GT(written, 0u);
  for (int i = 0; i < 60; ++i)
    physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_bodies_written(*sc), written) << "a sleeping body was written back";
  EXPECT_NEAR(position_y(*box), -0.5f, 0.05f);
}

TEST_F(PhysicsManagerTest, SleepingBodyPoseMovedByAScriptIsSnappedBack) {
  auto [sc, lyr] = make_scene();
  auto box = add_box_on_ground(*lyr, -0.5f);
  for (int i = 0; i < 600; ++i)
    physics->debug_step(*sc, kFixedDt);
  const float rest_y = position_y(*box);
  auto* pose = dynamic_cast<genie::pose_component*>(box->find_component("PoseComponent"_key));
  pose->set_position(5.0f, -20.0f); // a teleport that never reaches the body
  physics->debug_step(*sc, kFixedDt);
  EXPECT_FLOAT_EQ(position_y(*box), rest_y);
  EXPECT_NEAR(pose->position().x, 0.0f, 0.05f);
}

TEST_F(PhysicsManagerTest, MultiStepTickMatchesSingleSteps) {
  // The same falling box, stepped 5 times in one tick() and by 5 debug_step()s.
  auto [sc_tick, lyr_tick] = make_scene();
  auto box_tick = add_box_on_ground(*lyr_tick, -4.0f);
  physics->reset_clock(1.0f); // a long frame: tick() runs kMaxStepsPerTick (5) steps
  physics->tick(*sc_tick);
  ASSERT_EQ(physics->last_step_count(*sc_tick), 5);

  auto other_events = genie::event_manager::instantiate();
  auto other = genie::physics_manager::instantiate(other_events);
  auto [sc_steps, lyr_steps] = make_scene();
  auto box_steps = add_box_on_ground(*lyr_steps, -4.0f);
  for (int i = 0; i < 5; ++i)
    other->debug_step(*sc_steps, kFixedDt);

  EXPECT_FLOAT_EQ(position_y(*box_tick), position_y(*box_steps));
  EXPECT_GT(position_y(*box_tick), -4.0f);
}

TEST_F(PhysicsManagerTest, StepsALongFrameDroppedDoNotRunWhilePaused) {
  auto [sc, lyr] = make_scene();
  auto box = add_box_on_ground(*lyr, -4.0f);
  auto time = std::make_shared<genie::game_time>();
  physics->set_game_time(time);
  physics->reset_clock(1.0f); // a long frame, of which tick() simulates 5 steps
  physics->tick(*sc);
  ASSERT_EQ(physics->last_step_count(*sc), 5);
  const float y = position_y(*box);

  time->set_scale(0.0f);
  physics->tick(*sc);
  EXPECT_EQ(physics->last_step_count(*sc), 0);
  EXPECT_FLOAT_EQ(position_y(*box), y);
}

TEST_F(PhysicsManagerTest, TriggerCallbackRemovingAnObjectMidTickIsSafe) {
  auto [sc, lyr] = make_scene();
  auto zone = make_object_with_pose("Zone", 0.0f, 0.0f);
  add_trigger(*zone);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});
  auto visitor = make_object_with_pose("Visitor", 0.0f, 0.0f);
  add_rigidbody(*visitor, "Dynamic"_key);
  lyr->add_object("Visitor"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visitor)});
  genie::layer* layer_ptr = lyr.get();
  genie::object* visitor_ptr = visitor.get();
  bool removed = false;
  zone->addMethod("on_enter"_rkey, method{[&](dynamic&, const dynamic&) -> dynamic {
    if (!removed) {
      removed = true;
      layer_ptr->remove_subtree(*visitor_ptr);
      genie::remove_collection_entry(*layer_ptr, "objects"_key, "Visitor"_key);
    }
    return dynamic{};
  }});
  physics->reset_clock(1.0f);
  EXPECT_NO_THROW(physics->tick(*sc));
  EXPECT_TRUE(removed);
  EXPECT_EQ(physics->debug_live_body_count(*sc), 0u);
  EXPECT_NO_THROW(physics->tick(*sc));
}

// ── fast small bodies: step rate, casts, contacts (spec/11_physics) ──────────

namespace {

/// Two balls of radius 2 on a top-down table: no gravity, no friction.
struct BallTest : PhysicsManagerTest {
  genie::scene_ptr sc;
  std::shared_ptr<genie::layer> lyr;

  void SetUp() override {
    PhysicsManagerTest::SetUp();
    std::tie(sc, lyr) = make_scene();
  }

  struct ball {
    std::shared_ptr<genie::object> obj;
    std::shared_ptr<genie::rigidbody_component> rb;
    genie::vec2 at() const { return obj->pose()->position().xy(); }
    genie::vec2 velocity() const { return static_cast<genie::vec2>(genie::vec2_field_view((*rb)["velocity"_key])); }
  };

  ball add_ball(const std::string& name, float x, float y) {
    ball b{make_object_with_pose(name, x, y), nullptr};
    b.rb = add_rigidbody(*b.obj, "Dynamic"_key);
    (*b.rb)["shape"_key] = "Circle"_key;
    (*b.rb)["radius"_key] = 2.0f;
    (*b.rb)["friction"_key] = 0.0f;
    (*b.rb)["restitution"_key] = 0.95f;
    (*b.rb)["gravity_scale"_key] = 0.0f;
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(b.obj)});
    return b;
  }

  /// A wall 10 wide whose left side is at @p x.
  std::shared_ptr<genie::rigidbody_component> add_wall(float x) {
    auto wall = make_object_with_pose("Wall", x + 5.0f, 0.0f);
    auto rb = add_rigidbody(*wall, "Static"_key);
    (*rb)["width"_key] = 10.0f;
    (*rb)["height"_key] = 100.0f;
    (*rb)["friction"_key] = 0.0f;
    (*rb)["restitution"_key] = 0.75f;
    lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});
    return rb;
  }

  void step(int count, float dt = kFixedDt) {
    for (int i = 0; i < count; ++i)
      physics->debug_step(*sc, dt);
  }
};

} // namespace

TEST_F(BallTest, AHighStepRateDeflectsAFastBallExactly) {
  constexpr float dt = 1.0f / 1920.0f;
  auto cue = add_ball("Cue", -30.0f, 2.0f); // off centre by half a ball: 30 degrees
  auto target = add_ball("Target", 0.0f, 0.0f);
  step(1, dt);
  cue.rb->set_linear_velocity(140.0f, 0.0f);
  for (int i = 0; i < 1920 && target.velocity().x == 0.0f; ++i)
    step(1, dt);
  step(4, dt);
  const genie::vec2 v = target.velocity();
  EXPECT_NEAR(std::atan2(-v.y, v.x) * 57.29578f, 30.0f, 1.0f);
  EXPECT_NEAR(std::hypot(v.x, v.y), 140.0f * 0.975f * std::cos(30.0f / 57.29578f), 2.0f);
}

TEST_F(BallTest, StepRateSetsTheStepsOfATick) {
  EXPECT_EQ(physics->step_rate(), 60);
  physics->tick(*sc);
  physics->set_step_rate(1920);
  physics->reset_clock(0.5f); // a stall
  physics->tick(*sc);
  EXPECT_EQ(physics->last_step_count(*sc), 160); // 5 / 60 s, as with 5 steps of the default rate
  physics->set_step_rate(1);
  EXPECT_EQ(physics->step_rate(), 30);
}

TEST_F(BallTest, AStallIsNotCaughtUpLater) {
  physics->tick(*sc);
  physics->reset_clock(10.0f); // a long stall
  physics->tick(*sc);
  EXPECT_EQ(physics->last_step_count(*sc), 5);
  physics->tick(*sc); // at once: as in a pause, hardly any time is due
  EXPECT_LT(physics->last_step_count(*sc), 5);
}

TEST_F(BallTest, RestitutionCombineChoosesTheRule) {
  const auto rebound = [&](const char* ball_rule, const char* wall_rule) {
    std::tie(sc, lyr) = make_scene();
    physics->reset_worlds();
    auto ball = add_ball("Ball", 0.0f, 0.0f);
    auto wall = add_wall(10.0f);
    (*ball.rb)["restitution_combine"_key] = bison::key_t{ball_rule};
    (*wall)["restitution_combine"_key] = bison::key_t{wall_rule};
    step(1);
    ball.rb->set_linear_velocity(40.0f, 0.0f);
    step(30);
    return -ball.velocity().x / 40.0f;
  };
  EXPECT_NEAR(rebound("Maximum", "Maximum"), 0.95f, 0.01f);
  EXPECT_NEAR(rebound("Average", "Maximum"), 0.85f, 0.01f);
  EXPECT_NEAR(rebound("Average", "Multiply"), 0.7125f, 0.01f);
  EXPECT_NEAR(rebound("Maximum", "Minimum"), 0.75f, 0.01f);
}

TEST_F(BallTest, RestitutionCombineCanChangeWhilePlaying) {
  auto ball = add_ball("Ball", 0.0f, 0.0f);
  add_wall(10.0f);
  step(1);
  (*ball.rb)["restitution_combine"_key] = "Minimum"_key;
  ball.rb->set_linear_velocity(40.0f, 0.0f);
  step(30);
  EXPECT_NEAR(ball.velocity().x, -30.0f, 0.5f);
}

TEST_F(BallTest, LinearFrictionTakesTheSameSpeedEachSecondAndStops) {
  auto ball = add_ball("Ball", 0.0f, 0.0f);
  (*ball.rb)["linear_friction"_key] = 32.0f;
  step(1);
  ball.rb->set_linear_velocity(48.0f, 64.0f); // speed 80
  step(60);
  EXPECT_NEAR(std::hypot(ball.velocity().x, ball.velocity().y), 48.0f, 0.1f);
  EXPECT_NEAR(ball.velocity().x / ball.velocity().y, 0.75f, 1e-3f);
  step(95);
  EXPECT_FLOAT_EQ(ball.velocity().x, 0.0f);
  EXPECT_FLOAT_EQ(ball.velocity().y, 0.0f);
  EXPECT_NEAR(std::hypot(ball.at().x, ball.at().y), 100.0f, 1.0f); // v * v / (2 * friction)
}

TEST_F(BallTest, TeleportMovesAMovingAndASleepingBody) {
  auto ball = add_ball("Ball", 0.0f, 0.0f);
  add_wall(10.0f);
  step(1);
  ball.rb->set_linear_velocity(6.0f, 0.0f);
  step(1);
  ball.rb->teleport(50.0f, 20.0f); // to the other side of the wall
  step(1);
  EXPECT_NEAR(ball.at().x, 50.1f, 0.01f);
  EXPECT_NEAR(ball.at().y, 20.0f, 0.01f);
  EXPECT_NEAR(ball.velocity().x, 6.0f, 0.01f);

  ball.rb->set_linear_velocity(0.0f, 0.0f);
  step(120); // asleep
  ball.rb->teleport(-20.0f, 5.0f);
  step(120);
  EXPECT_FLOAT_EQ(ball.at().x, -20.0f);
  EXPECT_FLOAT_EQ(ball.at().y, 5.0f);
}

TEST_F(BallTest, CircleCastStopsWhereTheCirclesTouch) {
  auto target = add_ball("Target", 0.0f, 0.0f);
  add_wall(40.0f);
  step(1);
  const auto hit = physics->circle_cast(*sc, {-30.0f, 2.0f}, {60.0f, 2.0f}, 2.0f);
  ASSERT_TRUE(hit);
  EXPECT_EQ(hit->object_id, target.obj->id());
  EXPECT_NEAR(hit->centre.x, -std::sqrt(12.0f), 0.02f);
  EXPECT_NEAR(hit->centre.y, 2.0f, 1e-4f);
  EXPECT_NEAR(hit->distance, 30.0f - std::sqrt(12.0f), 0.02f);
  EXPECT_NEAR(hit->normal.x, -std::cos(30.0f / 57.29578f), 0.01f);
  EXPECT_NEAR(hit->normal.y, 0.5f, 0.01f);

  // A ray passes above it where the circle does not.
  EXPECT_FALSE(physics->ray_cast(*sc, {-30.0f, 2.5f}, {30.0f, 2.5f}));
  EXPECT_TRUE(physics->circle_cast(*sc, {-30.0f, 2.5f}, {30.0f, 2.5f}, 2.0f));
  EXPECT_FALSE(physics->circle_cast(*sc, {-30.0f, 4.5f}, {30.0f, 4.5f}, 2.0f));

  genie::ray_cast_options options;
  options.ignore_object = target.obj->id();
  const auto wall = physics->circle_cast(*sc, {-30.0f, 0.0f}, {60.0f, 0.0f}, 2.0f, options);
  ASSERT_TRUE(wall);
  EXPECT_NEAR(wall->centre.x, 38.0f, 0.02f);
  EXPECT_NEAR(wall->normal.x, -1.0f, 1e-3f);
}

TEST_F(BallTest, CircleCastFromATouchingShapeHitsItOnlyWhenMovingIntoIt) {
  auto target = add_ball("Target", 0.0f, 0.0f);
  step(1);
  const auto into = physics->circle_cast(*sc, {-4.0f, 0.0f}, {10.0f, 0.0f}, 2.0f);
  ASSERT_TRUE(into);
  EXPECT_NEAR(into->distance, 0.0f, 0.01f); // within Box2D's slop
  EXPECT_NEAR(into->normal.x, -1.0f, 1e-3f);
  // Overlapping a little, as resting bodies do.
  const auto pressed = physics->circle_cast(*sc, {-3.98f, 0.0f}, {10.0f, 0.0f}, 2.0f);
  ASSERT_TRUE(pressed);
  EXPECT_FLOAT_EQ(pressed->distance, 0.0f);
  EXPECT_NEAR(pressed->normal.x, -1.0f, 1e-3f);
  EXPECT_FALSE(physics->circle_cast(*sc, {-3.98f, 0.0f}, {-20.0f, 0.0f}, 2.0f));
  EXPECT_FALSE(physics->circle_cast(*sc, {-4.0f, 0.0f}, {-20.0f, 0.0f}, 2.0f));
  EXPECT_FALSE(physics->circle_cast(*sc, {0.5f, 0.0f}, {20.0f, 0.0f}, 2.0f)); // starts inside
}

TEST_F(BallTest, CircleCastBisonMethodReportsTheCentre) {
  add_ball("Target", 0.0f, 0.0f);
  step(1);
  dynamic params;
  params["scene"_key] = dynamic_ptr{std::static_pointer_cast<dynamic>(sc)};
  params["from_x"_key] = -30.0f;
  params["from_y"_key] = 0.0f;
  params["to_x"_key] = 30.0f;
  params["to_y"_key] = 0.0f;
  params["radius"_key] = 2.0f;
  dynamic result = physics->call("circle_cast"_key, params);
  EXPECT_TRUE(result.as<bool>("hit"_key));
  EXPECT_NEAR(result.as<float>("centre_x"_key), -4.0f, 0.02f);
  EXPECT_NEAR(result.as<float>("x"_key), -2.0f, 0.02f);
}

TEST_F(BallTest, CollisionBeginTellsHowHardAndWhere) {
  auto cue = add_ball("Cue", -10.0f, 0.0f);
  auto target = add_ball("Target", 0.0f, 0.0f);
  std::map<genie::object*, dynamic_ptr> seen;
  for (auto* b : {&cue, &target})
    events->subscribe("collision_begin"_key, b->obj->id(),
        [&seen, obj = b->obj.get()](const genie::event& e) { seen[obj] = e.params; });
  step(1);
  cue.rb->set_linear_velocity(24.0f, 0.0f);
  step(60);
  ASSERT_EQ(seen.size(), 2u);
  const auto normal = [&](ball& b) { return seen[b.obj.get()]->as<std::vector<float>>("normal"_key).at(0); };
  EXPECT_NEAR(seen[cue.obj.get()]->as<float>("speed"_key), 24.0f, 0.1f);
  EXPECT_NEAR(seen[target.obj.get()]->as<float>("speed"_key), 24.0f, 0.1f);
  EXPECT_NEAR(normal(cue), -1.0f, 1e-3f); // out of the other body
  EXPECT_NEAR(normal(target), 1.0f, 1e-3f);
  EXPECT_NEAR(seen[cue.obj.get()]->as<std::vector<float>>("point"_key).at(0), -2.0f, 0.3f);
}

// ── Box2D workers (spec/59_main_loop_performance DESIGN 4.3) ─────────────────

namespace {

/// Final positions and rotations of a pile of boxes and balls dropped into
/// a walled pit, stepped with @p workers threads.
std::vector<float> settle_pile(int32_t workers) {
  genie::register_engine_classes();
  auto events = genie::event_manager::instantiate();
  auto physics = genie::physics_manager::instantiate(events);
  physics->set_workers(workers);
  EXPECT_EQ(physics->worker_count(), static_cast<std::size_t>(workers));

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  (*sc)["cell_size"_key] = 1.0f;
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  const auto add_body = [&](const std::string& name, float x, float y, bison::key_t type, float w, float h,
                            bool circle) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = type;
    (*rb)["width"_key] = w;
    (*rb)["height"_key] = h;
    if (circle) {
      (*rb)["shape"_key] = "Circle"_key;
      (*rb)["radius"_key] = w * 0.5f;
    }
    obj->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return obj;
  };
  add_body("Floor", 0.0f, 5.0f, "Static"_key, 80.0f, 10.0f, false);
  add_body("Left", -40.0f, -30.0f, "Static"_key, 4.0f, 70.0f, false);
  add_body("Right", 40.0f, -30.0f, "Static"_key, 4.0f, 70.0f, false);
  std::vector<std::shared_ptr<genie::object>> bodies;
  for (int i = 0; i < 600; ++i) {
    const float x = -34.0f + static_cast<float>(i % 34) * 2.0f + (i / 34 % 2 ? 0.5f : 0.0f);
    const float y = -2.0f - static_cast<float>(i / 34) * 2.2f;
    bodies.push_back(add_body("B" + std::to_string(i), x, y, "Dynamic"_key, 1.4f, 1.4f, i % 3 == 0));
  }
  for (int step = 0; step < 90; ++step)
    physics->debug_step(*sc, 1.0f / 60.0f);

  std::vector<float> out;
  for (auto& obj : bodies) {
    auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
    const genie::vec2 p = genie::vec2_field_view((*pose)["position"_key]);
    out.push_back(p.x);
    out.push_back(p.y);
    out.push_back(pose->get_as<float>("rotation"_key, 0.0f));
  }
  return out;
}

} // namespace

TEST(PhysicsWorkers, ResultsDoNotDependOnTheWorkerCount) {
  const std::vector<float> serial = settle_pile(1);
  const std::vector<float> parallel = settle_pile(4);
  ASSERT_EQ(serial.size(), parallel.size());
  std::size_t moved = 0;
  for (std::size_t i = 0; i < serial.size(); ++i) {
    ASSERT_EQ(serial[i], parallel[i]) << "value " << i << " (bit-identical)";
    moved += serial[i] != 0.0f ? 1 : 0;
  }
  EXPECT_GT(moved, serial.size() / 2) << "the pile actually fell";
}

TEST(PhysicsWorkers, TheCountIsFixedOnceAWorldExists) {
  auto [sc, lyr] = PhysicsManagerTest::make_scene();
  genie::register_engine_classes();
  auto physics = genie::physics_manager::instantiate(genie::event_manager::instantiate());
  physics->set_workers(1);
  EXPECT_EQ(physics->worker_count(), 1u);
  physics->set_workers(12);
  EXPECT_EQ(physics->worker_count(), 8u) << "clamped";
  physics->set_workers(0);
  EXPECT_GE(physics->worker_count(), 1u) << "auto";
  EXPECT_LE(physics->worker_count(), 4u);
  physics->debug_step(*sc, 1.0f / 60.0f);
  EXPECT_THROW(physics->set_workers(2), std::runtime_error);
}

// ── collision layers (spec/11_physics "Collision layers") ────────────────────

namespace {

struct CollisionLayerTest : BallTest {
  void SetUp() override {
    dynamic_ptr settings = extensions::from_json(R"({"physics": {"layers": ["Player", "Enemy"]}})");
    genie::config::load_layers({settings});
    BallTest::SetUp();
  }
  void TearDown() override { genie::config::load_layers({}); }

  static void put_on(const ball& b, const char* layer, const char* collides_with) {
    (*b.rb)["collision_layer"_key] = std::string{layer};
    (*b.rb)["collides_with"_key] = std::string{collides_with};
  }
};

} // namespace

TEST_F(CollisionLayerTest, BodiesTouchWhenEachListHasTheOther) {
  // Whether a ball thrown at another moves it.
  const auto meets = [&](const char* mine, const char* my_list, const char* other, const char* others_list) {
    std::tie(sc, lyr) = make_scene();
    physics->reset_worlds();
    auto a = add_ball("A", 0.0f, 0.0f);
    auto b = add_ball("B", 10.0f, 0.0f);
    put_on(a, mine, my_list);
    put_on(b, other, others_list);
    step(1);
    a.rb->set_linear_velocity(60.0f, 0.0f);
    step(30);
    return b.velocity().x > 1.0f;
  };
  EXPECT_TRUE(meets("Player", "", "Enemy", ""));
  EXPECT_TRUE(meets("Player", "Default, Enemy", "Enemy", "Player"));
  EXPECT_FALSE(meets("Player", "Default", "Enemy", ""));
  EXPECT_FALSE(meets("Player", "", "Enemy", "Default"));
  EXPECT_FALSE(meets("Enemy", "Default, Player", "Enemy", "Default, Player"));
  EXPECT_FALSE(meets("", "None", "", ""));
  EXPECT_TRUE(meets("Misspelt", "", "", "Default")); // counts as Default
}

TEST_F(CollisionLayerTest, ALayerChangedWhilePlayingAppliesToTheNextStep) {
  auto a = add_ball("A", 0.0f, 0.0f);
  auto b = add_ball("B", 10.0f, 0.0f);
  put_on(b, "Enemy", "");
  step(1);
  put_on(a, "Player", "Default"); // hurt: enemies pass through
  a.rb->set_linear_velocity(60.0f, 0.0f);
  step(20);
  EXPECT_GT(a.at().x, 15.0f);
  EXPECT_EQ(b.velocity().x, 0.0f);
  put_on(a, "Player", "");
  a.rb->set_linear_velocity(-60.0f, 0.0f);
  step(20);
  EXPECT_LT(b.velocity().x, -1.0f);
}

TEST_F(BallTest, ABodyTypeChangedWhilePlayingAppliesToTheNextStep) {
  auto wall = add_ball("Wall", 0.0f, 0.0f);
  auto ball = add_ball("Ball", 20.0f, 0.0f);
  (*wall.rb)["body_type"_key] = "Static"_key;
  step(1);
  ball.rb->set_linear_velocity(-60.0f, 0.0f);
  step(40);
  EXPECT_EQ(wall.at().x, 0.0f);
  EXPECT_GT(ball.at().x, 1.0f) << "stopped by the static one";

  // Dynamic, it can be pushed; a velocity set together with the type counts.
  (*wall.rb)["body_type"_key] = "Dynamic"_key;
  wall.rb->set_linear_velocity(0.0f, 30.0f);
  step(10);
  const float moved = wall.at().y;
  EXPECT_GT(moved, 3.0f);

  // Kinematic, it keeps its motion, and nothing pushes it.
  (*wall.rb)["body_type"_key] = "Kinematic"_key;
  step(10);
  EXPECT_GT(wall.at().y, moved + 3.0f);
  EXPECT_NEAR(wall.velocity().y, 30.0f, 0.5f);

  // Static, it stands where it is, and says so.
  (*wall.rb)["body_type"_key] = "Static"_key;
  step(1);
  const float stands = wall.at().y;
  step(10);
  EXPECT_EQ(wall.at().y, stands);
  EXPECT_EQ(wall.velocity().y, 0.0f);
}

TEST_F(CollisionLayerTest, TriggersNoticeOnlyTheirLayers) {
  auto zone = make_object_with_pose("Zone", 10.0f, 0.0f);
  auto trigger = add_trigger(*zone, 4.0f, 4.0f);
  (*trigger)["collides_with"_key] = std::string{"Player"};
  std::vector<bison::key_t> entered;
  record_calls_on(*zone, "on_enter"_key, entered);
  lyr->add_object("Zone"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(zone)});
  auto enemy = add_ball("EnemyBall", 0.0f, 1.0f);
  auto player = add_ball("PlayerBall", -10.0f, -1.0f);
  put_on(enemy, "Enemy", "");
  put_on(player, "Player", "");
  step(1);
  enemy.rb->set_linear_velocity(30.0f, 0.0f);
  player.rb->set_linear_velocity(30.0f, 0.0f);
  step(60);
  ASSERT_EQ(entered.size(), 1u);
  EXPECT_EQ(entered[0].id, player.obj->id().id);
}

TEST_F(CollisionLayerTest, CastsMeetTheLayersTheyAskFor) {
  auto enemy = add_ball("EnemyBall", 10.0f, 0.0f);
  auto player = add_ball("PlayerBall", 20.0f, 0.0f);
  put_on(enemy, "Enemy", "None"); // touches nothing, but can be seen
  put_on(player, "Player", "Default");
  step(1);
  genie::ray_cast_options options;
  const auto first = [&] {
    const auto hit = physics->ray_cast(*sc, {0.0f, 0.0f}, {40.0f, 0.0f}, options);
    return hit ? hit->object_id.id : 0u;
  };
  EXPECT_EQ(first(), enemy.obj->id().id);
  options.layers = "Player";
  EXPECT_EQ(first(), player.obj->id().id);
  const auto swept = physics->circle_cast(*sc, {0.0f, 0.0f}, {40.0f, 0.0f}, 1.0f, options);
  ASSERT_TRUE(swept);
  EXPECT_EQ(swept->object_id.id, player.obj->id().id);
  options.layers = "Default";
  EXPECT_EQ(first(), 0u);
}

// ── Buildings (spec/75_buildings/DESIGN.md section 5) ────────────────────────

TEST_F(PhysicsManagerTest, ABuildingStopsABodyButForItsOpenCells) {
  auto [sc, lyr] = make_scene();
  auto map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  map->use_assets(physics_tileset(), nullptr);
  map->set_tiles({{4, 0}}, {8}, std::nullopt, {genie::tile_face::building_south, 0});
  // Two bodies come from the east, in its rows 0 and 1.
  const auto walker = [&](const char* name, float y) {
    auto obj = make_object_with_pose(name, 9.0f, y);
    auto rb = add_rigidbody(*obj, "Dynamic"_key);
    (*rb)["width"_key] = 0.5f;
    (*rb)["height"_key] = 0.5f;
    (*rb)["gravity_scale"_key] = 0.0f;
    rb->set_linear_velocity(-4.0f, 0.0f);
    lyr->add_object(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return std::pair{obj, rb};
  };
  const auto [north, north_body] = walker("North", 0.5f);
  const auto [south, south_body] = walker("South", 1.5f);
  for (int i = 0; i < 120; ++i) {
    north_body->set_linear_velocity(-4.0f, 0.0f);
    south_body->set_linear_velocity(-4.0f, 0.0f);
    physics->debug_step(*sc, kFixedDt);
  }
  EXPECT_NEAR(position_x(*north), 7.25f, 0.1f); // at the wall, x = 7
  EXPECT_NEAR(position_x(*south), 6.25f, 0.1f); // in the open cell, x 6 to 7

  map->set_tiles({{4, 0}}, {0}, std::nullopt, {genie::tile_face::building_south, 0});
  physics->debug_step(*sc, kFixedDt);
  EXPECT_EQ(physics->debug_tilemap_shape_count(*sc, map_obj->id()), 0u);
}
