// MIT License © 2026 Binary Dice Games
/// @file test_package_play_mode.cpp
/// @brief Play mode rehearses the player's package boundaries
///        (spec/36_asset_packages step 10).
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/package_commands.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/toolchains/asset_processor.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;
using bdg::genie::testing::scratch_dir;

namespace {

/// @brief Packages `core` (startup), `sfx`, `music` and `caves` (holding
///        `caves/cave.scene`, which links `music`); scene "Demo" in no
///        package links nothing.
struct PackagePlayModeTest : public test::GenieSessionTest {
  scratch_dir dir;

  void SetUp() override {
    test::GenieSessionTest::SetUp();
    std::string cache = R"({"entries": [)";
    bool first = true;
    for (const auto& [package, file] :
         {std::pair{"core", "core/logo.png"}, std::pair{"sfx", "sfx/beep.ogg"}, std::pair{"music", "music/theme.ogg"},
          std::pair{"caves", "caves/cave.scene"}}) {
      dir.write(std::string("assets/") + package + "/" + package + ".package.meta", "{}");
      write(file, "x");
      cache += std::string(first ? "" : ",") + R"({"meta_path": ")" + package + R"(/x.meta", "signature": "0", )" +
          R"("outputs": [")" + file + R"("]})";
      first = false;
    }
    dir.write(std::string("resources/") + genie::toolchains::kAssetCacheFileName, cache + "]}");
    write("misc/loose.txt", "x");
    genie::project proj;
    proj.assets_dir = dir.path / "assets";
    proj.resources_dir = dir.path / "resources";
    proj.startup_package = "core";
    ctx_->package_manager->configure(proj);

    auto cave = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    cave->set_packages({"music"});
    cave->save("caves/cave.scene", ctx_->resource_dir);
    auto demo = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    demo->save("demo.scene", ctx_->resource_dir);
    ctx_->scene_manager->load("demo.scene", "Demo"_key);
    ctx_->editor_manager->set_active_scene("Demo"_key);
    ctx_->editor_manager->enter_edit_mode(*ctx_); // a session starts simulating
  }

  void write(const std::string& rel, const std::string& text) {
    auto p = ctx_->resource_dir / rel;
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
  }
  bool readable(const std::string& rel) const { return ctx_->files->read_all(rel).has_value(); }
};

} // namespace

TEST_F(PackagePlayModeTest, PlayRefusesFilesOfUnlinkedPackagesAndStopLiftsIt) {
  EXPECT_TRUE(readable("sfx/beep.ogg")) << "edit mode reads everything";
  ctx_->editor_manager->play(*ctx_);
  EXPECT_TRUE(ctx_->package_manager->play_filter());
  EXPECT_EQ(ctx_->package_manager->find_package("sfx/beep.ogg"), "sfx");
  EXPECT_FALSE(readable("sfx/beep.ogg"));
  EXPECT_NE(ctx_->files->describe_missing("sfx/beep.ogg").find("package \"sfx\""), std::string::npos);
  EXPECT_TRUE(readable("core/logo.png")) << "the startup package is always mounted";
  EXPECT_TRUE(readable("misc/loose.txt")) << "files in no package only warn";

  ctx_->editor_manager->stop(*ctx_);
  EXPECT_TRUE(readable("sfx/beep.ogg"));
}

TEST_F(PackagePlayModeTest, OnlyFilesThatExistAreReportedAsNotShipping) {
  const auto warnings = [](const std::string& text) {
    genie::log_filter filter;
    filter.text = text;
    return genie::log_snapshot(filter).size();
  };
  write("misc/unpackaged.txt", "x");
  ctx_->editor_manager->play(*ctx_);
  EXPECT_TRUE(readable("misc/unpackaged.txt"));
  EXPECT_FALSE(readable("misc/no_such_file.txt")); // as an import looks for several names
  ctx_->editor_manager->stop(*ctx_);
  EXPECT_EQ(warnings("\"misc/unpackaged.txt\" is not in any package"), 1u);
  EXPECT_EQ(warnings("no_such_file.txt"), 0u);
}

TEST_F(PackagePlayModeTest, LinksMadeBeforePlayAreHonoured) {
  ctx_->editor_manager->execute(*ctx_, genie::set_scene_packages_command::link(*ctx_, "Demo"_key, "sfx"));
  ctx_->editor_manager->play(*ctx_);
  EXPECT_TRUE(readable("sfx/beep.ogg"));
  EXPECT_FALSE(readable("music/theme.ogg"));
  ctx_->editor_manager->stop(*ctx_);
}

TEST_F(PackagePlayModeTest, ASceneLoadedWhilePlayingBringsItsPackages) {
  ctx_->editor_manager->play(*ctx_);
  ASSERT_FALSE(readable("music/theme.ogg"));
  ctx_->scene_manager->load("caves/cave.scene", "Cave"_key);
  EXPECT_TRUE(readable("music/theme.ogg")) << "cave.scene links music";
  ctx_->scene_manager->unload("Cave"_key);
  ctx_->begin_scene_frame();
  EXPECT_FALSE(readable("music/theme.ogg")) << "unloaded with its scene";
  ctx_->editor_manager->stop(*ctx_);
}

TEST_F(PackagePlayModeTest, AScriptMountMakesAPackageReadable) {
  ctx_->editor_manager->play(*ctx_);
  ctx_->package_manager->mount("sfx");
  EXPECT_TRUE(readable("sfx/beep.ogg"));
  ctx_->editor_manager->stop(*ctx_);
}
