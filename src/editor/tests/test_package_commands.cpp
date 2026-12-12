// MIT License © 2026 Binary Dice Games
/// @file test_package_commands.cpp
/// @brief Linking and unlinking a scene's packages in the editor
///        (spec/36_asset_packages step 9).
#include <gtest/gtest.h>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/package_commands.hpp"
#include "src/packaging/tests/scratch_dir.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/toolchains/asset_processor.hpp"

#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;
using genie::set_scene_packages_command;
using bdg::genie::testing::scratch_dir;

namespace {

using names = std::vector<std::string>;

/// @brief Scene "Demo" with object "Speaker" playing `sfx/beep.ogg`, which
///        the loose-mode declarations assign to package `sfx`; packages
///        `music` and `core` (startup) exist too.
struct PackageCommandsTest : public test::GenieSessionTest {
  scratch_dir dir;

  void SetUp() override {
    test::GenieSessionTest::SetUp();
    dir.write("assets/sfx/sfx.package.meta", "{}");
    dir.write("assets/music/music.package.meta", "{}");
    dir.write("assets/core/core.package.meta", "{}");
    dir.write(std::string("resources/") + genie::toolchains::kAssetCacheFileName,
              R"({"entries": [{"meta_path": "sfx/beep.meta", "signature": "0", "outputs": ["sfx/beep.ogg"]}]})");
    genie::project proj;
    proj.assets_dir = dir.path / "assets";
    proj.resources_dir = dir.path / "resources";
    proj.startup_package = "core";
    ctx_->package_manager->configure(proj);

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("demo.scene", ctx_->resource_dir);
    ctx_->scene_manager->load("demo.scene", "Demo"_key);

    auto speaker = genie::object::create("Speaker");
    auto audio = dynamic::create_instance("genie"_key, "AudioSourceComponent"_key);
    (*audio)["sound_name"_key] = std::string{"sfx/beep.ogg"};
    speaker->set_component("AudioSourceComponent"_key, audio);
    auto* layers = demo().findField<dynamic_ptr>("layers"_key);
    static_cast<genie::layer&>(*(*layers)->findField<dynamic_ptr>("L"_key)->get())
        .add_object("Speaker"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(speaker)});
    demo().reindex_objects();
  }

  genie::scene& demo() { return *ctx_->scene_manager->find("Demo"_key); }
  void exec(std::unique_ptr<genie::editor_command> cmd) { ctx_->editor_manager->execute(*ctx_, std::move(cmd)); }
};

} // namespace

TEST_F(PackageCommandsTest, LinkAndUnlinkAreUndoable) {
  auto link = set_scene_packages_command::link(*ctx_, "Demo"_key, "sfx");
  EXPECT_EQ(link->describe(*ctx_), "Link Package \"sfx\"");
  exec(std::move(link));
  exec(set_scene_packages_command::link(*ctx_, "Demo"_key, "music"));
  EXPECT_EQ(demo().packages(), (names{"sfx", "music"}));

  auto unlink = set_scene_packages_command::unlink(*ctx_, "Demo"_key, "sfx");
  EXPECT_EQ(unlink->describe(*ctx_), "Unlink Package \"sfx\"");
  exec(std::move(unlink));
  EXPECT_EQ(demo().packages(), (names{"music"}));

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(demo().packages(), (names{"sfx", "music"}));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(demo().packages().empty());
  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  EXPECT_EQ(demo().packages(), (names{"sfx"}));
}

TEST_F(PackageCommandsTest, LinkingTwiceKeepsOneEntry) {
  exec(set_scene_packages_command::link(*ctx_, "Demo"_key, "sfx"));
  exec(set_scene_packages_command::link(*ctx_, "Demo"_key, "sfx"));
  EXPECT_EQ(demo().packages(), (names{"sfx"}));
}

TEST_F(PackageCommandsTest, ObjectsUsingPackageNamesTheUsers) {
  EXPECT_EQ(genie::objects_using_package(*ctx_, "Demo"_key, "sfx"), (names{"Speaker"}));
  EXPECT_TRUE(genie::objects_using_package(*ctx_, "Demo"_key, "music").empty());
}

TEST_F(PackageCommandsTest, VisibleSetIsOwnStartupThenLinked) {
  auto& pm = *ctx_->package_manager;
  EXPECT_EQ(pm.package_names(), (names{"core", "music", "sfx"}));
  EXPECT_EQ(pm.startup_package(), "core");
  EXPECT_EQ(pm.visible_set_of("demo.scene", {"music"}), (names{"core", "music"}));
  EXPECT_EQ(pm.declaration_file("sfx"), "sfx/sfx.package.meta");
}

TEST_F(PackageCommandsTest, DroppingAnUnlinkedAssetLinksItsPackageInTheSameUndoStep) {
  const size_t depth = ctx_->editor_manager->undo_depth();
  {
    genie::drop_link_scope scope(*ctx_, "Demo"_key, "sfx/beep.ogg");
    EXPECT_EQ(scope.linked(), "sfx");
    exec(std::make_unique<genie::create_object_command>(
        "Demo"_key, "L"_key, std::nullopt, bdg::bison::key_t{"Dropped"}, "Dropped"));
  }
  EXPECT_EQ(demo().packages(), (names{"sfx"}));
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 1);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(demo().packages().empty());

  // A visible (or unpackaged) asset links nothing.
  genie::drop_link_scope visible(*ctx_, "Demo"_key, "core/logo.png");
  EXPECT_TRUE(visible.linked().empty());
}
