// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_persistence.cpp
 * @brief The demo project's saving & loading scene (spec/43_persistence PLAN
 *        step 8), played in-process with its real scripts: the hero picks up
 *        a gem, the game is quick-saved, a second gem is picked up, the save
 *        is loaded back -- the second gem returns and the global purse
 *        counts one gem again.
 *
 * Needs the baked demo project (`cmake --build build` bakes it); skipped
 * when it is missing.
 */
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/scripting/script_runtime.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui/imgui_renderer.hpp>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

using namespace bdg::bison;
namespace fs = std::filesystem;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;
using bkey = bdg::bison::key_t;

namespace {

class DemoPersistenceTest : public ::testing::Test {
 protected:
  void SetUp() override {
    const fs::path baked = fs::path{GENIE_DEMO_PROJECT_DIR} / "resources";
    if (!fs::exists(baked / "scenes" / "persistence.scene"))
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
    gs_->save_manager->set_directory(gs_->resource_dir / "saves");
    gs_->scene_manager->load("scenes/persistence.scene", bkey{"persistence"});
    gs_->scene_manager->set_active(bkey{"persistence"});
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

  genie::object* find(const genie::scene_ptr& sc, const std::string& name) {
    genie::object* found = nullptr;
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
  genie::object* level(const std::string& name) {
    return find(gs_->scene_manager->active_scene(), name);
  }

  int purse_gems() {
    genie::object* purse = find(gs_->scene_manager->global_scene(), "Purse");
    if (!purse)
      return -1;
    auto state =
        gs_->script_manager->runtime()->script_state(purse->id().id, 0);
    return state ? state->get_as<int32_t>("gems"_key, -1) : -1;
  }

  /// Teleport the hero onto @p gem and let the Gem script pick it up.
  void pick_up(const std::string& gem) {
    genie::object* g = level(gem);
    ASSERT_NE(g, nullptr) << gem;
    auto* gp = dynamic_cast<genie::pose_component*>(
        g->find_component("PoseComponent"_key));
    auto at = (*gp)["position"_key].as<std::vector<float>>();
    genie::object* hero = level("Hero");
    ASSERT_NE(hero, nullptr);
    dynamic_cast<genie::pose_component*>(
        hero->find_component("PoseComponent"_key))
        ->set_position(at[0], at[1]);
    for (int i = 0; i < 20 && level(gem); ++i)
      frames(1);
  }

  genie::save_status wait(uint32_t id) {
    genie::save_status st;
    for (int i = 0; i < 2000; ++i) {
      frames(1);
      st = gs_->save_manager->status(id);
      if (st.state == genie::save_state::done ||
          st.state == genie::save_state::failed)
        break;
    }
    return st;
  }

  test::session_host host_{std::make_unique<wish::null_renderer>()};
  genie::context* gs_ = nullptr;
  wish::imgui_renderer renderer_;
};

} // namespace

TEST_F(DemoPersistenceTest, QuickSaveAndLoadRestoreGemsAndThePurse) {
  ASSERT_NE(level("Gem0"), nullptr);
  ASSERT_EQ(purse_gems(), 0) << "SaveDemo created the global Purse";
  pick_up("Gem0");
  EXPECT_EQ(level("Gem0"), nullptr);
  EXPECT_EQ(purse_gems(), 1);

  float capture_ms = -1.0f;
  gs_->event_manager->subscribe(
      "game_save_finished"_key, [&](const genie::event& e) {
        capture_ms = e.params->get_as<float>("capture_ms"_key, -1.0f);
      });
  genie::save_request save;
  save.slot = "quick";
  save.objects = {level("Dynamic")->id().id, level("Hero")->id().id};
  ASSERT_EQ(wait(gs_->save_manager->save(save)).state, genie::save_state::done);

  EXPECT_GE(capture_ms, 0.0f);
  std::cout << "[demo] save capture_ms: " << capture_ms << "\n"; // spec 43 PLAN
  RecordProperty("capture_ms", std::to_string(capture_ms));

  pick_up("Gem1");
  EXPECT_EQ(purse_gems(), 2);

  genie::load_request load;
  load.slot = "quick";
  ASSERT_EQ(wait(gs_->save_manager->load(load)).state, genie::save_state::done);
  frames(3);
  EXPECT_NE(level("Gem1"), nullptr) << "the second gem is back";
  EXPECT_EQ(level("Gem0"), nullptr) << "the first stays collected";
  EXPECT_EQ(purse_gems(), 1) << "the purse is restored from the global tree";
}
