// MIT License © 2026 Binary Dice Games
/// @file test_property_animation.cpp
/// @brief AnimationComponent binding, playback and cross-fade
///        (spec/37_animation_system steps 3-4).
#include <gtest/gtest.h>

#include "src/animation/animatable.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/animation_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <chrono>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

genie::anim_key key_at(int frame, genie::anim_value value) {
  genie::anim_key k;
  k.frame = frame;
  k.value = std::move(value);
  return k;
}

/// 10 frames per second: "move" runs x 0 -> 10 over 1 s on the root, rotates
/// "head" and hides "missing". "high" holds x = 100, "turn" only rotates.
genie::animation_data test_animations() {
  using genie::anim_type;
  genie::animation_data data;
  for (const char* name : {"move", "high", "turn", "swap", "grow"}) {
    data.add_clip(name);
    data.find(name)->frame_rate = 10.0f;
    data.find(name)->duration = 10;
  }
  auto vec = [](float x) { return genie::anim_value{std::vector<float>{x, 0.0f}}; };
  data.set_key("move", {}, "PoseComponent", "position", anim_type::Vector, key_at(0, vec(0)));
  data.set_key("move", {}, "PoseComponent", "position", anim_type::Vector, key_at(10, vec(10)));
  data.set_key("move", {"head"}, "PoseComponent", "rotation", anim_type::Float, key_at(0, 0.0f));
  data.set_key("move", {"head"}, "PoseComponent", "rotation", anim_type::Float, key_at(10, 1.0f));
  data.set_key("move", {"missing"}, "", "visible", anim_type::Bool, key_at(0, false));
  data.set_key("high", {}, "PoseComponent", "position", anim_type::Vector, key_at(0, vec(100)));
  data.set_key("turn", {"head"}, "PoseComponent", "rotation", anim_type::Float, key_at(0, 3.0f));
  // "grow" changes a trigger's shape (spec/74_shapes).
  data.set_key("grow", {}, "TriggerComponent", "radius", anim_type::Float, key_at(0, 10.0f));
  data.set_key("grow", {}, "TriggerComponent", "radius", anim_type::Float, key_at(10, 30.0f));
  // "swap" changes the sprite's image and glow (spec/42_sprite_surface).
  data.set_key("swap", {}, "SpriteComponent", "image", anim_type::String, key_at(0, std::string{"a.atlas#one"}));
  data.set_key("swap", {}, "SpriteComponent", "image", anim_type::String, key_at(5, std::string{"b.atlas#two"}));
  data.set_key("swap", {}, "SpriteComponent", "emissive", anim_type::Float, key_at(0, 0.0f));
  data.set_key("swap", {}, "SpriteComponent", "emissive", anim_type::Float, key_at(10, 1.0f));
  return data;
}

class PropertyAnimationTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{5000};
    sync = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
    const auto dir = wish::context_wlock{*sync}->resource_dir;
    ASSERT_TRUE(genie::save_animation_binary(test_animations(), dir / "hero.anim"));
    assets = genie::asset_manager::instantiate(dir, sync);
    events = genie::event_manager::instantiate();
    manager = std::make_shared<genie::property_animation_manager>(events, assets);

    assets->load("hero.anim", "AnimationAsset"_key);
    for (int i = 0; i < 400 && loaded_revision() == 0; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT_GT(loaded_revision(), 0);

    scene = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer)});
    hero = make("hero");
    head = make("head");
    hero->add_child("head"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(head)});
    auto comp = dynamic::create_instance("genie"_key, "AnimationComponent"_key);
    (*comp)["asset"_key] = std::string{"hero.anim"};
    hero->set_component("AnimationComponent"_key, comp);
    layer->add_object("hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hero)});
  }

  int32_t loaded_revision() {
    auto asset = std::dynamic_pointer_cast<genie::animation_asset>(assets->find("hero.anim", "AnimationAsset"_key));
    return asset ? asset->revision() : 0;
  }

  static std::shared_ptr<genie::object> make(const std::string& name) {
    auto obj = genie::object::create(name);
    obj->set_component("PoseComponent"_key, dynamic::create_instance("genie"_key, "PoseComponent"_key));
    return obj;
  }

  genie::animation_component& animation() {
    return *dynamic_cast<genie::animation_component*>(hero->find_component("AnimationComponent"_key));
  }
  static float x_of(genie::object& obj) {
    return obj.find_component("PoseComponent"_key)->get_as<std::vector<float>>("position"_key, {0, 0})[0];
  }
  static float rotation_of(genie::object& obj) {
    return obj.find_component("PoseComponent"_key)->get_as<float>("rotation"_key, 0.0f);
  }
  void step(float dt) { manager->debug_step(*scene, dt); }

  wish::sync_context_ptr sync;
  genie::asset_manager_ptr assets;
  genie::event_manager_ptr events;
  genie::property_animation_manager_ptr manager;
  std::shared_ptr<genie::scene> scene;
  std::shared_ptr<genie::layer> layer;
  std::shared_ptr<genie::object> hero, head;
};

TEST_F(PropertyAnimationTest, PlaysDescendantsAndLoops) {
  animation().play("move");
  step(0.0f);
  step(0.5f);
  EXPECT_FLOAT_EQ(x_of(*hero), 5.0f);
  EXPECT_FLOAT_EQ(rotation_of(*head), 0.5f);
  EXPECT_TRUE(animation().is_playing());
  step(0.75f);
  EXPECT_NEAR(x_of(*hero), 2.5f, 1e-4f);
}

TEST_F(PropertyAnimationTest, OncePlaybackHoldsTheLastFrameAndReportsEnd) {
  int starts = 0, ends = 0;
  events->subscribe("animation_start"_key, [&](const genie::event&) { ++starts; });
  events->subscribe("animation_end"_key, [&](const genie::event&) { ++ends; });
  animation().play("move", 0.0f, false);
  step(0.0f);
  step(2.0f);
  step(1.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 10.0f);
  EXPECT_FALSE(animation().is_playing());
  EXPECT_EQ(starts, 1);
  EXPECT_EQ(ends, 1);
}

TEST_F(PropertyAnimationTest, PauseSeekResumeAndNegativeSpeed) {
  animation().play("move");
  animation().pause();
  step(0.5f);
  EXPECT_FLOAT_EQ(x_of(*hero), 0.0f);
  animation().seek(0.8f);
  step(0.5f);
  EXPECT_FLOAT_EQ(x_of(*hero), 8.0f);
  animation().resume();
  (*hero->find_component("AnimationComponent"_key))["speed"_key] = -1.0f;
  step(0.3f);
  EXPECT_NEAR(x_of(*hero), 5.0f, 1e-4f);
}

TEST_F(PropertyAnimationTest, AutoplayUsesTheAnimationField) {
  (*hero->find_component("AnimationComponent"_key))["animation"_key] = std::string{"high"};
  step(0.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 100.0f);
}

TEST_F(PropertyAnimationTest, UnboundTracksWarnOnceAndTheRestPlays) {
  genie::log_clear();
  animation().play("move");
  step(0.0f);
  step(0.5f);
  step(0.1f);
  int warnings = 0;
  for (const auto& entry : genie::log_snapshot(genie::log_filter{}))
    if (entry.message.find("missing") != std::string::npos)
      ++warnings;
  EXPECT_EQ(warnings, 1);
  EXPECT_NEAR(x_of(*hero), 6.0f, 1e-4f);
}

TEST_F(PropertyAnimationTest, DuplicateSiblingNamesBindToTheFirstInOrder) {
  auto second = make("head");
  (*second)["sibling_order"_key] = int32_t{1};
  hero->add_child("head2"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(second)});
  animation().play("turn");
  step(0.0f);
  EXPECT_FLOAT_EQ(rotation_of(*head), 3.0f);
  EXPECT_FLOAT_EQ(rotation_of(*second), 0.0f);
}

TEST_F(PropertyAnimationTest, NearestComponentWins) {
  genie::animation_data inner;
  inner.add_clip("own");
  inner.set_key("own", {}, "PoseComponent", "rotation", genie::anim_type::Float, key_at(0, 9.0f));
  auto asset = std::dynamic_pointer_cast<genie::animation_asset>(assets->find("hero.anim", "AnimationAsset"_key));
  auto data = *asset->data();
  data.clips.push_back(inner.clips[0]);
  asset->set_data(std::move(data));
  auto comp = dynamic::create_instance("genie"_key, "AnimationComponent"_key);
  (*comp)["asset"_key] = std::string{"hero.anim"};
  (*comp)["animation"_key] = std::string{"own"};
  head->set_component("AnimationComponent"_key, comp);
  animation().play("turn");
  step(0.0f);
  EXPECT_FLOAT_EQ(rotation_of(*head), 9.0f);
}

TEST_F(PropertyAnimationTest, PlayByReflectionAndStopRestore) {
  dynamic params;
  params["name"_key] = std::string{"high"};
  animation().call("play"_key, params);
  step(0.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 100.0f);
  dynamic stop;
  stop["restore"_key] = true;
  animation().call("stop"_key, stop);
  step(0.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 0.0f);
  EXPECT_FALSE(animation().is_playing());
}

TEST_F(PropertyAnimationTest, CrossFadeBlendsSharedAndOneSidedProperties) {
  animation().play("high");
  step(0.0f);
  animation().play("turn", 1.0f);
  step(0.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 100.0f);
  EXPECT_FLOAT_EQ(rotation_of(*head), 0.0f);
  step(0.5f);
  // x is only in the outgoing side: halfway back to its rest value 0.
  EXPECT_FLOAT_EQ(x_of(*hero), 50.0f);
  // 3 rad blends from the rest value 0 by the shortest arc.
  EXPECT_FLOAT_EQ(rotation_of(*head), 1.5f);
  step(0.5f);
  EXPECT_FLOAT_EQ(x_of(*hero), 0.0f);
  EXPECT_FLOAT_EQ(rotation_of(*head), 3.0f);
}

TEST_F(PropertyAnimationTest, InterruptedFadeIsContinuous) {
  animation().play("high");
  step(0.0f);
  animation().play("turn", 1.0f);
  step(0.5f);
  const float x = x_of(*hero);
  const float r = rotation_of(*head);
  animation().play("high", 1.0f);
  step(0.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), x);
  EXPECT_FLOAT_EQ(rotation_of(*head), r);
  step(1.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 100.0f);
  EXPECT_FLOAT_EQ(rotation_of(*head), 0.0f);
}

TEST_F(PropertyAnimationTest, PlayBeforeTheAssetLoadsIsApplied) {
  const auto dir = wish::context_wlock{*sync}->resource_dir;
  ASSERT_TRUE(genie::save_animation_binary(test_animations(), dir / "late.anim"));
  (*hero->find_component("AnimationComponent"_key))["asset"_key] = std::string{"late.anim"};
  animation().play("high");
  for (int i = 0; i < 400 && x_of(*hero) != 100.0f; ++i) {
    step(0.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_FLOAT_EQ(x_of(*hero), 100.0f);
}

TEST_F(PropertyAnimationTest, ASecondHierarchyReusesTheAsset) {
  auto twin = make("twin");
  auto comp = dynamic::create_instance("genie"_key, "AnimationComponent"_key);
  (*comp)["asset"_key] = std::string{"hero.anim"};
  (*comp)["animation"_key] = std::string{"high"};
  twin->set_component("AnimationComponent"_key, comp);
  layer->add_object("twin"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(twin)});
  step(0.0f);
  EXPECT_FLOAT_EQ(x_of(*twin), 100.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 0.0f);
}

TEST_F(PropertyAnimationTest, ASavedAndReloadedSceneStillAnimates) {
  (*hero->find_component("AnimationComponent"_key))["animation"_key] = std::string{"high"};
  const auto dir = wish::context_wlock{*sync}->resource_dir;
  scene->save("saved.scene", dir);
  auto loaded = genie::scene::load("saved.scene", dir);
  ASSERT_TRUE(loaded);
  genie::object* reloaded = nullptr;
  loaded->for_each_component<genie::animation_component>(
      "AnimationComponent"_key, [&](genie::layer&, genie::object& obj, genie::animation_component&) {
        reloaded = &obj;
      });
  ASSERT_NE(reloaded, nullptr);
  manager->debug_step(*loaded, 0.0f);
  EXPECT_FLOAT_EQ(x_of(*reloaded), 100.0f);
}

TEST_F(PropertyAnimationTest, CloneKeepsTheComponentType) {
  auto clone = animation().clone_ptr();
  EXPECT_NE(dynamic_cast<genie::animation_component*>(clone.get()), nullptr);
}

} // namespace

TEST_F(PropertyAnimationTest, AnImageTrackSwapsTheSprite) {
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  hero->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  animation().play("swap");
  step(0.0f);
  EXPECT_EQ(mesh->current_image(), "a.atlas#one");
  step(0.6f);
  EXPECT_EQ(mesh->current_image(), "b.atlas#two");
  EXPECT_NEAR(mesh->emissive(), 0.6f, 1e-4f);
}

// spec/66 CPU-8: the asset is kept between frames, until the manager's entry
// is replaced.
TEST_F(PropertyAnimationTest, AShapeFollowsItsAnimatedFields) {
  auto trigger = dynamic::instantiate<genie::trigger_component>("genie"_key, "TriggerComponent"_key);
  (*trigger)["shape"_key] = "Circle"_key;
  hero->set_component("TriggerComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(trigger)});
  animation().play("grow");
  step(0.0f);
  EXPECT_FALSE(trigger->shape().contains({15.0f, 0.0f}));
  const auto revision = trigger->shape_revision();
  step(0.5f);
  EXPECT_TRUE(trigger->shape().contains({15.0f, 0.0f}));
  EXPECT_NE(trigger->shape_revision(), revision); // physics rebuilds its sensor
}

TEST_F(PropertyAnimationTest, AReplacedAssetIsPickedUp) {
  animation().play("move");
  step(0.0f);
  step(0.5f);
  ASSERT_FLOAT_EQ(x_of(*hero), 5.0f);

  genie::animation_data data = test_animations();
  data.set_key("move", {}, "PoseComponent", "position", genie::anim_type::Vector,
      key_at(10, genie::anim_value{std::vector<float>{40.0f, 0.0f}}));
  const auto dir = wish::context_wlock{*sync}->resource_dir;
  ASSERT_TRUE(genie::save_animation_binary(data, dir / "hero.anim"));
  assets->unload("hero.anim", "AnimationAsset"_key);
  assets->load_sync("hero.anim", "AnimationAsset"_key);
  step(0.0f);
  EXPECT_FLOAT_EQ(x_of(*hero), 20.0f);
}
