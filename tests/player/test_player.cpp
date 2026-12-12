// MIT License © 2026 Binary Dice Games
/**
 * @file test_player.cpp
 * @brief The player-only build (GENIE_PLAYER_ONLY, spec/20_webassembly): no
 *        editor classes, a bare GameShell, and game-only options.
 */
#include <gtest/gtest.h>

#include "app/app_client.hpp"
#include "app/app_options.hpp"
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

#ifndef GENIE_PLAYER_ONLY
#error "test_player.cpp belongs to a GENIE_PLAYER_ONLY build"
#endif

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace app = bdg::genie::app;
namespace test = bdg::genie::test;
namespace fs = std::filesystem;

namespace {

/// A loose (baked) project with one empty scene, played by the app client.
class PlayerTest : public test::GenieServerTest {
 protected:
  void configure_server(genie::server& srv) override {
    genie::register_engine_classes();
    dir_ = fs::temp_directory_path() /
        ("genie_player_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(dir_);
    fs::create_directories(dir_ / "resources" / "scenes");
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc->add_layer("World"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("scenes/level.scene", dir_ / "resources");
    std::ofstream(dir_ / "genie.project") << R"({"startup_scene": "scenes/level.scene"})";
    srv.set_project(genie::project::open(dir_));
  }

  void TearDown() override {
    test::GenieServerTest::TearDown();
    fs::remove_all(dir_);
  }

  std::unique_ptr<genie::client> make_client(rmi::transport::memory_client_transport transport) override {
    app::app_client_options options{"scenes/level.scene", app::app_mode::game, {}};
    return std::make_unique<app::app_client>(std::move(transport), options, [] { return true; });
  }

  app::app_client& client() { return static_cast<app::app_client&>(*client_); }

  fs::path dir_;
};

app::flag_map command_line(const std::string& name, const std::string& value) {
  return {{name, app::flag_value{value, true}}};
}

} // namespace

TEST_F(PlayerTest, ShowsOnlyTheGameViewWithoutEditorOrOverlay) {
  client().setup();
  with_context([&](genie::context& gs) {
    EXPECT_NE(gs.scene_manager->find("level"_key), nullptr);
    EXPECT_EQ(gs.editor_manager, nullptr);
    EXPECT_EQ(gs.overlay_bar, nullptr);
    EXPECT_NE(gs.player_window, nullptr);
    int game_views = 0;
    for (const auto& [path, elem] : gs.ui_objects) {
      if (!elem)
        continue;
      const auto klass = elem->get_as<key_t>(dynamic::CLASS, key_t{});
      EXPECT_FALSE(klass == "MenuBar"_key || klass == "Shortcut"_key) << path;
      if (klass == "Viewport"_key && elem->get_as<bool>("game_view"_key, false)) {
        ++game_views;
        // The default configured resolution is 1280x720.
        EXPECT_EQ(elem->get_as<std::vector<float>>("reference_size"_key, {}), (std::vector<float>{1280.0f, 720.0f}))
            << path;
      }
    }
    EXPECT_EQ(game_views, 1);
  });
}

TEST(PlayerOptionsTest, GameModeIsTheDefaultAndTheOnlyOne) {
  EXPECT_EQ(app::parse_app_options({}).mode, app::app_mode::game);
  EXPECT_FALSE(app::parse_app_options({}).rebake);
  try {
    app::parse_app_options(command_line("mode", "editor"));
    FAIL() << "expected an app_error";
  } catch (const app::app_error& e) {
    EXPECT_EQ(e.code(), app::kExitBadOption);
  }
}
