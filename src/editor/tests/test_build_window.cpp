// MIT License © 2026 Binary Dice Games
/// @file test_build_window.cpp
/// @brief The editor's Build commands and window (spec/36_asset_packages
///        step 11).
#include <gtest/gtest.h>

#include "src/editor/build_window.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_shell.hpp"
#include "src/events/event_manager.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/toolchains/asset_processor.hpp"

#include "src/rmi/rmi.hpp"

#include <ui/ui_element.hpp>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;
using bdg::genie::testing::scratch_dir;

namespace {

/// @brief An editor shell on scene "Demo", with a source project holding
///        one package `core` (startup) with `core/main.scene`.
class BuildWindowTest : public test::GenieSessionTest {
 protected:
  scratch_dir dir;
  genie::project proj;
  std::optional<bdg::bison::rmi::proxy::dynamic> proxy_;
  genie::editor_shell* shell_ = nullptr;
  std::string root_;

  void SetUp() override {
    test::GenieSessionTest::SetUp();
    dir.write("assets/core/core.package.meta", "{}");
    auto main = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    std::filesystem::create_directories(dir.path / "resources/core");
    main->save("core/main.scene", dir.path / "resources");
    dir.write(std::string("resources/") + genie::toolchains::kAssetCacheFileName,
              R"({"entries": [{"meta_path": "core/main.meta", "signature": "0", "outputs": ["core/main.scene"]}]})");
    proj.root = dir.path;
    proj.manifest = dir.path / "genie.project";
    proj.name = "t";
    proj.startup_scene = "core/main.scene";
    proj.startup_package = "core";
    proj.assets_dir = dir.path / "assets";
    proj.resources_dir = dir.path / "resources";
    proj.build_dir = dir.path / "build";
    proj.packages_dir = dir.path / "build" / "packages";
    ctx_->package_manager->configure(proj);

    auto demo = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    demo->save("demo.scene", ctx_->resource_dir);
    ctx_->scene_manager->load("demo.scene", "Demo"_key);
    proxy_.emplace(client_->instantiate("genie"_key, "EditorShell"_key).get());
    ASSERT_TRUE(proxy_->valid());
    dynamic params;
    params["scene"_key] = std::string{"Demo"};
    proxy_->set(std::move(params)).get();
    for (const auto& [k, h] : ctx_->top_level_handlers)
      if (auto* sh = dynamic_cast<genie::editor_shell*>(h)) {
        shell_ = sh;
        root_ = sh->root_key();
      }
    ASSERT_NE(shell_, nullptr);
    ctx_->editor_manager->enter_edit_mode(*ctx_);
  }

  void TearDown() override {
    if (ctx_->package_manager)
      ctx_->package_manager->wait_build(std::chrono::seconds(60));
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  wish::ui_element_ptr at(const std::string& path) const {
    auto it = ctx_->ui_objects.find(path);
    return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
  }
  /// @brief Click @p path (absolute ui path) through its top-level handler.
  void click(const std::string& path) {
    auto w = at(path);
    ASSERT_TRUE(w) << path;
    const std::string top = path.substr(0, path.find('.'));
    auto h = ctx_->top_level_handlers.find(bdg::bison::key_t{top});
    ASSERT_NE(h, ctx_->top_level_handlers.end()) << top;
    h->second->on_event((*w)["__wish_id"_key].as<bdg::bison::key_t>(), "clicked"_key, dynamic{});
  }
  /// @brief Wait for the build, then deliver its events.
  void finish_build() {
    ASSERT_TRUE(ctx_->package_manager->wait_build(std::chrono::seconds(60)));
    ctx_->event_manager->dispatch({"package_build_progress"_key, "package_build_finished"_key});
  }
  genie::build_window& builder() { return *shell_->builder(); }
};

bool contains(const std::vector<std::string>& lines, const std::string& needle) {
  for (const auto& l : lines)
    if (l.find(needle) != std::string::npos)
      return true;
  return false;
}

} // namespace

TEST_F(BuildWindowTest, UnsavedSceneAsksFirstAndASuccessfulBuildClosesTheWindow) {
  click(root_ + ".menu.file.build");
  ASSERT_FALSE(builder().prompt_root().empty()) << "the new scene is not saved";
  EXPECT_TRUE(builder().window_root().empty());
  click(builder().prompt_root() + ".vbox.buttons.nosave");
  ASSERT_FALSE(builder().window_root().empty());
  const std::string window = builder().window_root();
  finish_build();
  EXPECT_TRUE(contains(builder().log_lines(), "Build succeeded")) << ::testing::PrintToString(builder().log_lines());
  EXPECT_TRUE(at(window)->get_as<bool>("__request_close__"_key, false));
  EXPECT_TRUE(std::filesystem::exists(proj.catalog_file()));
}

TEST_F(BuildWindowTest, PromptCancelStartsNothing) {
  click(root_ + ".menu.file.build");
  ASSERT_FALSE(builder().prompt_root().empty());
  click(builder().prompt_root() + ".vbox.buttons.cancel");
  EXPECT_TRUE(builder().window_root().empty());
  EXPECT_EQ(ctx_->package_manager->current_build().state, genie::package_build_state::idle);
}

TEST_F(BuildWindowTest, AFailedBuildStaysOpenWithTheErrorAndClose) {
  std::filesystem::remove(dir.path / "assets/core/core.package.meta");
  ctx_->package_manager->refresh_declarations();
  click(root_ + ".menu.file.build");
  click(builder().prompt_root() + ".vbox.buttons.nosave");
  finish_build();
  const std::string window = builder().window_root();
  ASSERT_FALSE(window.empty());
  EXPECT_FALSE(at(window)->get_as<bool>("__request_close__"_key, false));
  auto result = at(window + ".vbox.result");
  ASSERT_TRUE(result);
  EXPECT_TRUE(result->get_as<bool>("visible"_key, false));
  EXPECT_NE(result->get_as<std::string>("text"_key, "").find("Build failed"), std::string::npos);
  EXPECT_EQ(at(window + ".vbox.button")->get_as<std::string>("label"_key, ""), "Close");
}

TEST_F(BuildWindowTest, BuildIsDisabledInPlayModeAndRefusedWhileRunning) {
  click(root_ + ".menu.edit.play");
  EXPECT_FALSE(at(root_ + ".toolbar.build")->get_as<bool>("enabled"_key, true));
  EXPECT_FALSE(builder().request_build(*ctx_, {}, false, {}));
  click(root_ + ".menu.edit.play"); // Stop
  EXPECT_TRUE(at(root_ + ".toolbar.build")->get_as<bool>("enabled"_key, false));

  ctx_->package_manager->build(false, false);
  EXPECT_FALSE(builder().request_build(*ctx_, {}, false, {})) << "one build at a time";
  finish_build();
}

TEST_F(BuildWindowTest, TheEditorPumpDeliversBuildEvents) {
  click(root_ + ".menu.file.build");
  click(builder().prompt_root() + ".vbox.buttons.nosave");
  ASSERT_TRUE(ctx_->package_manager->wait_build(std::chrono::seconds(60)));
  server_->pump_editor_events();
  EXPECT_TRUE(contains(builder().log_lines(), "Build succeeded"));
}
