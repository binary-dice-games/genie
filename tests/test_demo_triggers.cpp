// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_triggers.cpp
 * @brief The demo project's triggers scene, played in-process with its real
 *        scripts: each gem the hero picks up adds to the score label.
 *
 * Needs the baked demo project (`cmake --build build` bakes it); skipped
 * when it is missing.
 */
#include <gtest/gtest.h>

#include "src/imgui/genie_ui_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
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

class DemoTriggersTest : public ::testing::Test {
 protected:
  void SetUp() override {
    const fs::path baked = fs::path{GENIE_DEMO_PROJECT_DIR} / "resources";
    if (!fs::exists(baked / "scenes" / "triggers.scene"))
      GTEST_SKIP() << "demo project not baked";
    host_.start();
    gs_ = host_.ctx;
    ASSERT_NE(gs_, nullptr);
    for (const char* dir :
         {"scenes", "prefabs", "scripts", "textures", "fonts", "audio"})
      fs::copy(
          baked / dir,
          gs_->resource_dir / dir,
          fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    gs_->scene_manager->load("scenes/triggers.scene", bkey{"triggers"});
    gs_->scene_manager->set_active(bkey{"triggers"});
    frames(5);
  }

  void TearDown() override {
    host_.stop();
  }

  void frames(int n) {
    for (int i = 0; i < n; ++i) {
      genie::update_session(renderer_, *gs_);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  genie::object* find(const std::string& name) {
    genie::object* found = nullptr;
    auto sc = gs_->scene_manager->active_scene();
    if (!sc)
      return nullptr;
    sc->for_each_layer_ordered([&](bkey, genie::layer& l) {
      l.for_each_descendant([&](genie::object& o) {
        if (!found && o.get_as<std::string>("name"_key) == name)
          found = &o;
      });
    });
    return found;
  }

  std::string score() {
    genie::object* label = find("Score");
    if (!label)
      return {};
    auto* text = label->find_component("TextComponent"_key);
    return text ? (*text)["text"_key].as<std::string>() : std::string{};
  }

  genie::pose_component* pose(const std::string& name) {
    genie::object* o = find(name);
    return o ? dynamic_cast<genie::pose_component*>(
                   o->find_component("PoseComponent"_key))
             : nullptr;
  }

  /// Move @p gem onto the hero and let the Pickup script collect it. The gem
  /// moves because physics owns the pose of the hero's rigid body.
  void pick_up(const std::string& gem) {
    genie::pose_component* gp = pose(gem);
    genie::pose_component* hp = pose("Hero");
    ASSERT_NE(gp, nullptr) << gem;
    ASSERT_NE(hp, nullptr);
    auto at = (*hp)["position"_key].as<std::vector<float>>();
    gp->set_position(at[0], at[1]);
    for (int i = 0; i < 20 && find(gem); ++i)
      frames(1);
  }

  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  wish::imgui_renderer renderer_;
};

} // namespace

TEST_F(DemoTriggersTest, PickingUpGemsAddsToTheScore) {
  ASSERT_EQ(score(), "Gems: 0");
  pick_up("Gem0");
  EXPECT_EQ(find("Gem0"), nullptr);
  EXPECT_EQ(score(), "Gems: 1");
  pick_up("Gem1");
  EXPECT_EQ(score(), "Gems: 2");
}
