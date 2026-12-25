// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_worlds.cpp
 * @brief The demo project's worlds demo, played in-process with its real
 *        scripts: leaving a scene over an edge enters the one next door at the
 *        matching place, and edges that lead nowhere are closed.
 *
 * Needs the baked demo project (`cmake --build build` bakes it); skipped
 * when it is missing.
 */
#include <gtest/gtest.h>

#include "src/imgui/genie_ui_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui/imgui_renderer.hpp>

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

using namespace bdg::bison;
namespace fs = std::filesystem;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;
using bkey = bdg::bison::key_t;

namespace {

constexpr const char* kVillage = "scenes/world_village.scene";
constexpr const char* kForest = "scenes/world_forest.scene";
constexpr const char* kShore = "scenes/world_shore.scene";

class DemoWorldsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    const fs::path baked = fs::path{GENIE_DEMO_PROJECT_DIR} / "resources";
    if (!fs::exists(baked / kVillage))
      GTEST_SKIP() << "demo project not baked";
    host_.start();
    gs_ = host_.ctx;
    ASSERT_NE(gs_, nullptr);
    for (const char* dir : {"scenes", "worlds", "scripts", "textures", "fonts", "audio"})
      fs::copy(baked / dir, gs_->resource_dir / dir,
          fs::copy_options::recursive | fs::copy_options::overwrite_existing);
  }

  void TearDown() override {
    if (gs_)
      host_.stop();
  }

  /// Open @p path with the hero at a point. Physics owns the hero's pose once
  /// the scene runs, so from there on it has to walk.
  void open(const char* path, float x, float y) {
    // Registered, as the app does: load_async() finds the scene by its name.
    gs_->scene_manager->load(path, "demo"_rkey);
    gs_->scene_manager->set_active("demo"_key);
    ASSERT_NE(pose("Hero"), nullptr);
    pose("Hero")->set_position(x, y);
    frames(5);
  }

  void frames(int n) {
    for (int i = 0; i < n; ++i) {
      genie::update_session(renderer_, *gs_);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  std::string scene() {
    auto sc = gs_->scene_manager->active_scene();
    return sc ? sc->source_path() : std::string{};
  }

  genie::object* find(const std::string& name) {
    genie::object* found = nullptr;
    if (auto sc = gs_->scene_manager->active_scene())
      sc->for_each_layer_ordered([&](bkey, genie::layer& l) {
        l.for_each_descendant([&](genie::object& o) {
          if (!found && o.get_as<std::string>("name"_key) == name)
            found = &o;
        });
      });
    return found;
  }

  genie::pose_component* pose(const std::string& name) {
    genie::object* o = find(name);
    return o ? o->pose() : nullptr;
  }

  /// One frame in which the hero is pushed sideways. (A frame reads the real
  /// keyboard, so its keys cannot be pressed here. The hero's script stops it
  /// every frame before physics applies the push. The push is gentle: a slow
  /// frame runs several physics steps, which must not carry the hero far past
  /// the edge it crosses.)
  void push_hero(float x) {
    if (auto* hero = find("Hero"))
      if (auto* body =
              dynamic_cast<genie::rigidbody_component*>(hero->find_component("RigidbodyComponent"_key)))
        body->apply_linear_impulse(x * 10000.0f, 0.0f);
    frames(1);
  }

  /// Walk sideways until the scene is @p expected and has started.
  void walk(float x, const std::string& expected) {
    for (int i = 0; i < 500 && scene() != expected; ++i)
      push_hero(x);
    frames(3);
    ASSERT_EQ(scene(), expected);
    ASSERT_NE(pose("Hero"), nullptr);
  }

  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  wish::imgui_renderer renderer_;
};

} // namespace

TEST_F(DemoWorldsTest, WalkingOverAnEdgeEntersTheSceneNextDoor) {
  open(kVillage, 495.0f, 10.0f);
  // The village is centred on its (0, 0) and the forest's is its corner, so
  // the village's (512, 10) is the forest's (0, 266).
  walk(1.0f, kForest);
  EXPECT_GE(pose("Hero")->position().x, 0.0f);
  EXPECT_LT(pose("Hero")->position().x, 60.0f);
  EXPECT_NEAR(pose("Hero")->position().y, 266.0f, 1.0f);
  EXPECT_NEAR(pose("Main Camera")->position().x, 320.0f, 1.0f) << "on the hero, kept in bounds";

  walk(-1.0f, kVillage);
  EXPECT_GT(pose("Hero")->position().x, 450.0f) << "and back";
  EXPECT_NEAR(pose("Hero")->position().y, 10.0f, 1.0f);
}

TEST_F(DemoWorldsTest, OneEdgeCanLeadToTwoScenes) {
  // The forest is as tall as the village and the shore together.
  open(kForest, 15.0f, 600.0f);
  walk(-1.0f, kShore);
  EXPECT_GT(pose("Hero")->position().x, 450.0f);
  EXPECT_NEAR(pose("Hero")->position().y, -168.0f, 1.0f);
}

TEST_F(DemoWorldsTest, AnEdgeWithNoSceneBehindItIsClosed) {
  open(kVillage, -490.0f, 60.0f);
  for (int i = 0; i < 120; ++i)
    push_hero(-1.0f);
  EXPECT_EQ(scene(), kVillage);
  EXPECT_LT(pose("Hero")->position().x, -500.0f) << "it walked up to the edge";
  EXPECT_GT(pose("Hero")->position().x, -512.0f);
}
