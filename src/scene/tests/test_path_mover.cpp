// MIT License © 2026 Binary Dice Games
// Objects moving along shapes (spec/74_shapes/DESIGN.md section 3.4).
#include <gtest/gtest.h>

#include "src/config/game_time.hpp"
#include "src/events/event_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/path_follower_component.hpp"
#include "src/scene/path_mover.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::vec2;
using genie::vec3;

namespace {

constexpr float kDt = 1.0f / 60.0f;

template <class T>
dynamic_ptr as_dynamic(const std::shared_ptr<T>& p) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(p)};
}

class PathMoverTest : public ::testing::Test {
 protected:
  struct made {
    std::shared_ptr<genie::object> obj;
    std::shared_ptr<genie::pose_component> pose;
    std::shared_ptr<genie::path_follower_component> path;
    vec3 at() const {
      return pose->position();
    }
  };

  void SetUp() override {
    genie::register_engine_classes();
    events_ = genie::event_manager::instantiate();
    events_->subscribe("path_end"_key, [this](const genie::event& e) { ended_.push_back(e.source_id); });
    mover_ = std::make_shared<genie::path_mover>(events_);
    scene_ = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene_->add_layer("L"_key, as_dynamic(layer_));
  }

  /// An object that follows a Line at 10 units per second.
  made add(vec3 at, std::vector<float> points = {0, 0, 100, 0}, genie::object* parent = nullptr, bool follows = true) {
    made m;
    m.obj = genie::object::create("O" + std::to_string(count_));
    m.pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    m.pose->set_position(at.x, at.y, at.z);
    m.obj->set_component("PoseComponent"_key, as_dynamic(m.pose));
    if (follows) {
      m.path = dynamic::instantiate<genie::path_follower_component>("genie"_key, "PathFollowerComponent"_key);
      (*m.path)["points"_key] = std::move(points);
      (*m.path)["speed"_key] = 10.0f;
      m.obj->set_component("PathFollowerComponent"_key, as_dynamic(m.path));
    }
    attach(m.obj, parent);
    return m;
  }
  void attach(const std::shared_ptr<genie::object>& obj, genie::object* parent = nullptr) {
    const bdg::bison::key_t name{"O" + std::to_string(count_++)};
    if (parent)
      parent->add_child(name, as_dynamic(obj));
    else
      layer_->add_object(name, as_dynamic(obj));
  }
  std::shared_ptr<genie::rigidbody_component> add_body(made& m, const char* type, float width, float height) {
    auto body = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*body)["body_type"_key] = bdg::bison::key_t{type};
    (*body)["width"_key] = width;
    (*body)["height"_key] = height;
    m.obj->set_component("RigidbodyComponent"_key, as_dynamic(body));
    return body;
  }
  genie::physics_manager_ptr make_physics() {
    auto physics = genie::physics_manager::instantiate(events_);
    physics->set_before_step([this](genie::scene& sc, float dt) { mover_->step_bodies(sc, dt); });
    return physics;
  }
  void step(float seconds) {
    mover_->debug_step(*scene_, seconds);
  }

  static void expect_at(const made& m, vec3 want) {
    EXPECT_LT((m.at() - want).length(), 1e-2f)
        << m.at().x << "," << m.at().y << "," << m.at().z << " not " << want.x << "," << want.y << "," << want.z;
  }

  genie::event_manager_ptr events_;
  std::shared_ptr<genie::path_mover> mover_;
  std::shared_ptr<genie::scene> scene_;
  std::shared_ptr<genie::layer> layer_;
  std::vector<bdg::bison::key_t> ended_;
  int count_ = 0;
};

} // namespace

// ── Modes ────────────────────────────────────────────────────────────────────

TEST_F(PathMoverTest, PingPongTurnsRoundAtEachEnd) {
  auto m = add({5, 7, 0});
  step(3);
  expect_at(m, {35, 7, 0});
  step(8); // 10 past the end
  expect_at(m, {95, 7, 0});
  ASSERT_EQ(ended_.size(), 1u);
  EXPECT_EQ(ended_[0], m.obj->id());
  step(10); // to the start and back out by 10
  expect_at(m, {15, 7, 0});
  EXPECT_EQ(ended_.size(), 2u);
}

TEST_F(PathMoverTest, OnceStopsAndGoesAgainFromTheStart) {
  auto m = add({0, 0, 0});
  (*m.path)["mode"_key] = "Once"_key;
  step(50);
  expect_at(m, {100, 0, 0});
  EXPECT_FALSE(m.path->playing());
  EXPECT_EQ(ended_.size(), 1u);
  step(1);
  expect_at(m, {100, 0, 0});
  (*m.path)["playing"_key] = true;
  step(1);
  expect_at(m, {10, 0, 0});
}

TEST_F(PathMoverTest, LoopOnAnOpenWayStartsOver) {
  auto m = add({0, 0, 0});
  (*m.path)["mode"_key] = "Loop"_key;
  step(12);
  expect_at(m, {20, 0, 0});
  EXPECT_EQ(ended_.size(), 1u);
  step(30); // three more ends in one step
  expect_at(m, {20, 0, 0});
  EXPECT_EQ(ended_.size(), 4u);
}

TEST_F(PathMoverTest, NegativeSpeedGoesBackwards) {
  auto loop = add({0, 0, 0});
  (*loop.path)["mode"_key] = "Loop"_key;
  (*loop.path)["speed"_key] = -10.0f;
  auto once = add({0, 50, 0});
  (*once.path)["mode"_key] = "Once"_key;
  (*once.path)["speed"_key] = -10.0f;
  (*once.path)["distance"_key] = 30.0f;
  step(1);
  expect_at(loop, {90, 0, 0});
  expect_at(once, {20, 50, 0});
  step(5);
  expect_at(once, {0, 50, 0});
  EXPECT_FALSE(once.path->playing());
  (*once.path)["playing"_key] = true;
  step(1);
  expect_at(once, {90, 50, 0});
}

TEST_F(PathMoverTest, AClosedWayHasNoEndUnderLoop) {
  auto m = add({0, 0, 0}, {0, 0, 10, 0, 10, 10, 0, 10});
  (*m.path)["shape"_key] = "Polygon"_key;
  (*m.path)["mode"_key] = "Loop"_key;
  const float around = m.path->shape().length();
  ASSERT_NEAR(around, 40.0f, 1e-3f);
  step(4.5f);
  expect_at(m, {5, 0, 0});
  (*m.path)["speed"_key] = -10.0f;
  step(1);
  expect_at(m, {0, 5, 0});
  EXPECT_TRUE(ended_.empty());
  // The other modes do end, where they began.
  (*m.path)["mode"_key] = "Once"_key;
  step(10);
  expect_at(m, {0, 0, 0});
  EXPECT_EQ(ended_.size(), 1u);
}

TEST_F(PathMoverTest, WaitsAtPointsAndEnds) {
  auto m = add({0, 0, 0}, {0, 0, 10, 0, 10, 10});
  (*m.path)["wait"_key] = 2.0f;
  step(2.5f);
  expect_at(m, {10, 0, 0});
  step(1);
  expect_at(m, {10, 5, 0});
  step(1); // at the end since half a second
  expect_at(m, {10, 10, 0});
  step(1);
  expect_at(m, {10, 10, 0});
  step(1);
  expect_at(m, {10, 5, 0});
  EXPECT_EQ(ended_.size(), 1u);
}

TEST_F(PathMoverTest, SmallStepsReportAnEndOnce) {
  auto m = add({0, 0, 0}, {0, 0, 20, 0});
  (*m.path)["mode"_key] = "Once"_key;
  for (int i = 0; i < 130; ++i)
    step(kDt);
  expect_at(m, {20, 0, 0});
  EXPECT_FALSE(m.path->playing());
  EXPECT_EQ(ended_.size(), 1u);
}

TEST_F(PathMoverTest, SpeedZeroAndStoppedStandStill) {
  auto m = add({0, 0, 0});
  auto n = add({0, 9, 0});
  (*m.path)["speed"_key] = 0.0f;
  (*n.path)["playing"_key] = false;
  step(1);
  expect_at(m, {0, 0, 0});
  expect_at(n, {0, 9, 0});
}

TEST_F(PathMoverTest, ATinyWayAtGreatSpeedEnds) {
  auto m = add({0, 0, 0}, {0, 0, 0.01f, 0});
  (*m.path)["speed"_key] = 1e6f;
  step(1);
  EXPECT_LE(m.at().x, 0.011f);
}

TEST_F(PathMoverTest, FollowsTheGameClock) {
  auto m = add({0, 0, 0});
  auto time = std::make_shared<genie::game_time>();
  time->set_scale(0.0f);
  mover_->set_game_time(time);
  mover_->reset_clock(0.1f);
  mover_->tick(*scene_);
  expect_at(m, {0, 0, 0});
  time->set_scale(1.0f);
  mover_->reset_clock(0.1f);
  mover_->tick(*scene_);
  EXPECT_GE(m.at().x, 0.99f);
  EXPECT_LE(m.at().x, 2.51f); // clamped to a quarter second
}

TEST_F(PathMoverTest, LeavesOthersObjectsAlone) {
  auto m = add({0, 0, 0});
  mover_->set_remote_query([](const genie::object&) { return true; });
  step(1);
  expect_at(m, {0, 0, 0});
}

// ── Turning ──────────────────────────────────────────────────────────────────

TEST_F(PathMoverTest, FacesOrRotatesByTravel) {
  auto face = add({0, 0, 0}, {0, 0, 0, 10});
  (*face.path)["turn"_key] = "Face"_key;
  auto rotate = add({0, 0, 0}, {0, 0, 0, 10});
  (*rotate.path)["turn"_key] = "Rotate"_key;
  step(0.5f);
  EXPECT_NEAR(rotate.pose->as<float>("rotation"_key), static_cast<float>(M_PI) / 2, 1e-3f);
  const auto down = face.pose->get_as<bdg::bison::key_t>("facing"_key, {});
  step(1); // on the way back
  EXPECT_NEAR(std::abs(rotate.pose->as<float>("rotation"_key)), static_cast<float>(M_PI) / 2, 1e-3f);
  EXPECT_LT(rotate.pose->as<float>("rotation"_key), 0.0f);
  EXPECT_NE(face.pose->get_as<bdg::bison::key_t>("facing"_key, {}).id, down.id);
}

// ── The anchor ───────────────────────────────────────────────────────────────

TEST_F(PathMoverTest, TheFirstPointIsTheObject) {
  auto m = add({5, 5, 0}, {20, 0, 120, 0});
  step(1);
  expect_at(m, {15, 5, 0});
}

TEST_F(PathMoverTest, TheWayIsTurnedAndScaledWithTheObjectButNotItsSpeed) {
  auto m = add({10, 10, 0});
  m.pose->set_rotation(static_cast<float>(M_PI) / 2);
  m.pose->set_scale(2, 2);
  step(1);
  expect_at(m, {10, 20, 0});
  // Turning later moves the object only.
  m.pose->set_rotation(0);
  step(1);
  expect_at(m, {10, 30, 0});
}

TEST_F(PathMoverTest, TheWayMovesWithTheParent) {
  auto parent = add({100, 0, 0}, {}, nullptr, false);
  auto m = add({0, 5, 0}, {0, 0, 100, 0}, parent.obj.get());
  step(1);
  expect_at(m, {10, 5, 0});
  parent.pose->set_position(0, 50);
  step(1);
  expect_at(m, {20, 5, 0});
  const auto way = m.path->shape_transform().apply({0, 0});
  EXPECT_NEAR(way.x, 0.0f, 1e-3f); // where the gizmo draws it
  EXPECT_NEAR(way.y, 55.0f, 1e-3f);
}

TEST_F(PathMoverTest, TheShapeMethodsStayWithTheAnchor) {
  auto m = add({0, 0, 0});
  step(4);
  dynamic args;
  args["distance"_key] = 0.0f;
  const auto start = m.path->call("shape_point"_key, args).as<std::vector<float>>("value"_key);
  EXPECT_NEAR(start[0], 0.0f, 1e-3f);
}

TEST_F(PathMoverTest, RestartAnchorsWhereTheObjectIs) {
  auto m = add({0, 0, 0});
  step(12); // returning
  m.pose->set_position(40, 40);
  m.path->call("restart"_key, dynamic{});
  step(1);
  expect_at(m, {50, 40, 0});
}

TEST_F(PathMoverTest, ACloneStartsWhereItIsPut) {
  auto m = add({0, 0, 0});
  step(12); // returning, at 80
  made c;
  auto copy = m.obj->clone_ptr();
  c.obj = std::static_pointer_cast<genie::object>(std::static_pointer_cast<dynamic>(copy));
  (*c.obj)["id"_key] = "another"_key;
  c.pose = std::shared_ptr<genie::pose_component>(c.obj, c.obj->pose());
  c.pose->set_position(200, 30);
  attach(c.obj);
  step(1);
  expect_at(c, {210, 30, 0});
  expect_at(m, {70, 0, 0});
}

TEST_F(PathMoverTest, ASaveKeepsTheWayBack) {
  auto m = add({0, 0, 0});
  (*m.path)["wait"_key] = 1.0f;
  step(10.5f); // waiting at the far end, then to return
  const auto find = [&](bdg::bison::key_t id) { return id == m.obj->id() ? m.obj.get() : nullptr; };
  mover_->prepare_save({static_cast<std::uint32_t>(m.obj->id().id)}, find);
  made loaded;
  auto copy = m.obj->clone_ptr(); // as the save does
  (*copy)["id"_key] = m.obj->id();
  loaded.obj = std::static_pointer_cast<genie::object>(std::static_pointer_cast<dynamic>(copy));
  loaded.pose = std::shared_ptr<genie::pose_component>(loaded.obj, loaded.obj->pose());
  scene_ = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  scene_->add_layer("L"_key, as_dynamic(layer_));
  attach(loaded.obj);
  step(0.25f);
  expect_at(loaded, {100, 0, 0});
  step(1.25f);
  expect_at(loaded, {90, 0, 0});
  auto* path = loaded.obj->find_component("PathFollowerComponent"_key);
  EXPECT_TRUE(path->get_as<std::vector<float>>("progress"_key, {1.0f}).empty());
}

TEST_F(PathMoverTest, ASaveLeavesNothingInTheRunningGame) {
  auto m = add({0, 0, 0});
  step(1);
  mover_->prepare_save({static_cast<std::uint32_t>(m.obj->id().id)}, [&](bdg::bison::key_t) { return m.obj.get(); });
  EXPECT_FALSE(m.path->as<std::vector<float>>("progress"_key).empty());
  step(1);
  EXPECT_TRUE(m.path->as<std::vector<float>>("progress"_key).empty());
  expect_at(m, {20, 0, 0});
}

// ── Planes ───────────────────────────────────────────────────────────────────

TEST_F(PathMoverTest, KeepsTheHeightOnTheFloor) {
  auto m = add({0, 0, 12}, {0, 0, 0, 100});
  step(1);
  expect_at(m, {0, 10, 12});
}

TEST_F(PathMoverTest, KeepsTheDepthRowInAVerticalScene) {
  (*scene_)["physics_plane"_key] = "Vertical"_key;
  auto m = add({5, 32, 20}, {0, 0, 0, -100}); // y down: this goes up
  step(1);
  expect_at(m, {5, 32, 30});
  auto parent = add({100, 64, 7}, {}, nullptr, false);
  auto child = add({0, 3, 1}, {0, 0, 100, 0}, parent.obj.get());
  step(1);
  expect_at(child, {10, 3, 1});
}

// ── Bodies ───────────────────────────────────────────────────────────────────

TEST_F(PathMoverTest, AKinematicPlatformCarriesWhatStandsOnIt) {
  (*scene_)["physics_plane"_key] = "Vertical"_key;
  auto physics = make_physics();
  auto platform = add({0, 0, 0}, {0, 0, 60, 0});
  (*platform.path)["speed"_key] = 30.0f;
  add_body(platform, "Kinematic", 64, 8);
  auto crate = add({0, 0, 12}, {}, nullptr, false);
  add_body(crate, "Dynamic", 16, 16);
  float lowest = 1e9f, highest = -1e9f;
  for (int i = 0; i < 90; ++i) { // 1.5 s: 45 units
    step(kDt);
    physics->debug_step(*scene_, kDt);
    lowest = std::min(lowest, platform.at().z);
    highest = std::max(highest, platform.at().z);
  }
  EXPECT_NEAR(platform.at().x, 45.0f, 1.5f);
  EXPECT_NEAR(crate.at().x, platform.at().x, 4.0f);
  EXPECT_NEAR(lowest, 0.0f, 1e-2f);
  EXPECT_NEAR(highest, 0.0f, 1e-2f);
  for (int i = 0; i < 150; ++i) { // to the end and back to the start
    step(kDt);
    physics->debug_step(*scene_, kDt);
  }
  EXPECT_NEAR(platform.at().x, 0.0f, 1.5f);
  EXPECT_GT(crate.at().z, 10.0f); // still on it
}

TEST_F(PathMoverTest, WhatStandsOnAPlatformStaysWhenFramesAreUneven) {
  (*scene_)["physics_plane"_key] = "Vertical"_key;
  auto physics = make_physics();
  physics->set_units_per_meter(32.0f); // this strong a gravity needs it
  auto platform = add({0, 0, 0}, {0, 0, 160, 0});
  (*platform.path)["speed"_key] = 40.0f;
  (*platform.path)["wait"_key] = 1.0f;
  (*add_body(platform, "Kinematic", 72, 12))["friction"_key] = 0.9f;
  auto crate = add({0, 0, 20}, {}, nullptr, false);
  auto body = add_body(crate, "Dynamic", 28, 28);
  (*body)["friction"_key] = 0.9f;
  (*body)["gravity_scale"_key] = 30.0f;
  // Slow and hitching frames; physics makes at most 5 steps in one and the
  // rest later (physics_manager::tick()).
  const float frames[] = {0.016f, 0.03f, 0.007f, 0.05f, 0.016f, 0.15f, 0.02f, 0.033f};
  float backlog = 0.0f, far = 0.0f, late = 0.0f;
  for (int i = 0; i < 300; ++i) {
    const float dt = frames[i % 8];
    step(dt);
    backlog += dt;
    for (int n = 0; n < 5 && backlog >= kDt; ++n, backlog -= kDt)
      physics->debug_step(*scene_, kDt);
    far = std::max(far, std::abs(crate.at().x - platform.at().x));
    late = std::max(late, std::abs(platform.path->place(platform.path->distance()).x - platform.at().x));
  }
  EXPECT_LT(far, 8.0f);
  EXPECT_LT(late, 0.01f);
  EXPECT_GT(crate.at().z, 10.0f);
}

TEST_F(PathMoverTest, AKinematicBodyComesToRestAtItsEnd) {
  auto physics = make_physics();
  auto m = add({0, 0, 0}, {0, 0, 20, 0});
  (*m.path)["mode"_key] = "Once"_key;
  auto body = add_body(m, "Kinematic", 8, 8);
  for (int i = 0; i < 240; ++i) {
    step(kDt);
    physics->debug_step(*scene_, kDt);
  }
  EXPECT_NEAR(m.at().x, 20.0f, 0.05f);
  EXPECT_FALSE(m.path->driven);
  EXPECT_EQ(ended_.size(), 1u);
  const auto v = body->as<std::vector<float>>("velocity"_key);
  EXPECT_NEAR(v[0], 0.0f, 1e-3f);
  // Set elsewhere, it is put there.
  (*m.path)["distance"_key] = 0.0f;
  step(kDt);
  physics->debug_step(*scene_, kDt);
  EXPECT_NEAR(m.at().x, 0.0f, 0.05f);
}

TEST_F(PathMoverTest, ADynamicBodyIsLeftToPhysics) {
  auto m = add({0, 0, 0});
  add_body(m, "Dynamic", 8, 8);
  step(1);
  expect_at(m, {0, 0, 0});
  EXPECT_TRUE(m.path->warned);
}
