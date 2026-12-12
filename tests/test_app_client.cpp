// MIT License © 2026 Binary Dice Games
/**
 * @file test_app_client.cpp
 * @brief The genie app's client half (app/app_client) against a headless
 *        genie::server running on a project (spec/26_genie_app_and_demos
 *        DESIGN.md section 3.3).
 */
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "app/app_client.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/project.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include <filesystem>
#include <fstream>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace app = bdg::genie::app;
namespace test = bdg::genie::test;
namespace fs = std::filesystem;

namespace {

/// A project with a saved scene "scenes/level.scene" and an input map.
class AppClientTest : public test::GenieServerTest {
 protected:
  void configure_server(genie::server& srv) override {
    genie::register_engine_classes();
    dir_ = fs::temp_directory_path() /
        ("genie_app_client_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(dir_);
    fs::create_directories(dir_ / "resources" / "scenes");
    fs::create_directories(dir_ / "resources" / "input");
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc->add_layer("World"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("scenes/level.scene", dir_ / "resources");
    std::ofstream(dir_ / "resources" / "input" / "player.inputmap", std::ios::binary)
        << bdg::genie::test::baked_input_map(R"({"action_maps": [
        {"name": "Player", "actions": [{"name": "Jump", "kind": "button",
         "bindings": [{"device": "keyboard", "control": "space"}], "channels": ["jump"]}]}]})");
    std::ofstream(dir_ / "genie.project") << R"({"startup_scene": "scenes/level.scene"})";
    srv.set_project(genie::project::open(dir_));
  }

  void TearDown() override {
    test::GenieServerTest::TearDown();
    fs::remove_all(dir_);
  }

  std::unique_ptr<genie::client> make_client(rmi::transport::memory_client_transport transport) override {
    return std::make_unique<app::app_client>(std::move(transport), options_, [] { return true; });
  }

  bool has_ui_class(genie::context& gs, bdg::bison::key_t klass) {
    for (const auto& [path, elem] : gs.ui_objects)
      if (elem && elem->get_as<bdg::bison::key_t>(dynamic::CLASS, bdg::bison::key_t{}) == klass)
        return true;
    return false;
  }

  app::app_client& client() { return static_cast<app::app_client&>(*client_); }

  fs::path dir_;
  app::app_client_options options_{"scenes/level.scene", app::app_mode::editor, {"input/player.inputmap"}};
};

class AppClientGameTest : public AppClientTest {
 protected:
  void SetUp() override {
    options_.mode = app::app_mode::game;
    AppClientTest::SetUp();
  }
};

class AppClientMissingSceneTest : public AppClientTest {
 protected:
  void SetUp() override {
    options_.scene_path = "scenes/none.scene";
    AppClientTest::SetUp();
  }
};

} // namespace

TEST(AppClientNameTest, SceneIsNamedAfterItsFileStem) {
  EXPECT_EQ(app::app_client::scene_name_for("scenes/demos/lighting.scene"), "lighting");
  EXPECT_EQ(app::app_client::scene_name_for("hub.scene"), "hub");
}

TEST_F(AppClientTest, EditorModeLoadsTheSceneMapsAndTheEditorShell) {
  client().setup();
  with_context([&](genie::context& gs) {
    EXPECT_NE(gs.scene_manager->find("level"_key), nullptr);
    EXPECT_TRUE(gs.input_manager->is_action_map_enabled("Player"));
    EXPECT_TRUE(gs.editor_manager->ui_attached());
    EXPECT_TRUE(has_ui_class(gs, "Viewport"_key));
  });
}

TEST_F(AppClientGameTest, GameModeShowsOnlyTheGameView) {
  client().setup();
  with_context([&](genie::context& gs) {
    EXPECT_NE(gs.scene_manager->find("level"_key), nullptr);
    EXPECT_FALSE(gs.editor_manager->ui_attached());
    bool game_view = false;
    for (const auto& [path, elem] : gs.ui_objects)
      if (elem && elem->get_as<bdg::bison::key_t>(dynamic::CLASS, bdg::bison::key_t{}) == "Viewport"_key)
        game_view = game_view || elem->get_as<bool>("game_view"_key, false);
    EXPECT_TRUE(game_view);
  });
}

TEST_F(AppClientMissingSceneTest, MissingSceneIsASceneLoadError) {
  try {
    client().setup();
    FAIL() << "expected an app_error";
  } catch (const app::app_error& e) {
    EXPECT_EQ(e.code(), app::kExitSceneLoad);
    EXPECT_NE(std::string(e.what()).find("scenes/none.scene"), std::string::npos);
  }
}
