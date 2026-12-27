// MIT License Â© 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/asset_drop.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/audio_source.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/script_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;

// â”€â”€ Templates â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

TEST(AssetDropParse, PayloadSplitsIntoClassAndPath) {
  const auto asset = genie::parse_asset_payload("AtlasImage|a.atlas#hero");
  ASSERT_TRUE(asset);
  EXPECT_EQ(asset->asset_class, "AtlasImage");
  EXPECT_EQ(asset->path, "a.atlas#hero");
  for (const char* bad : {"", "AtlasImage", "|a.png", "SoundAsset|"})
    EXPECT_FALSE(genie::parse_asset_payload(bad)) << bad;
}

TEST(AssetDropParse, EveryBuiltInTemplateParsesAndIsNamedAfterTheAsset) {
  for (const char* cls : {"AtlasImage", "SoundAsset", "VideoAsset", "FontAsset", "ScriptAsset", "TilesetAsset",
           "AnimationAsset", "ShaderAsset"}) {
    const auto tmpl = genie::load_asset_template({}, {cls, "dir/thing.ext"});
    ASSERT_TRUE(tmpl) << cls;
    EXPECT_EQ(tmpl->name, "thing") << cls;
  }
  EXPECT_EQ(genie::load_asset_template({}, {"AtlasImage", "a.atlas#hero"})->name, "hero");
}

TEST(AssetDropParse, KindsWithoutATemplateAreNotAccepted) {
  EXPECT_TRUE(genie::accepts_asset_drop({}, "PrefabAsset"));
  EXPECT_TRUE(genie::accepts_asset_drop({}, "SoundAsset"));
  EXPECT_FALSE(genie::accepts_asset_drop({}, "WorldAsset"));
  EXPECT_FALSE(genie::load_asset_template({}, {"WorldAsset", "w.world"}));
}

TEST(AssetDropParse, AProjectFileReplacesOrAddsATemplate) {
  const auto dir = std::filesystem::temp_directory_path() / "genie_asset_drop_test";
  std::filesystem::create_directories(dir / "editor" / "asset_templates");
  const auto write = [&](const char* cls, const char* json) {
    std::ofstream(dir / "editor" / "asset_templates" / (std::string(cls) + ".json")) << json;
  };
  write("SoundAsset", R"({"name":"Sfx {name}"})");
  write("WorldAsset", R"({"name":"{name}"})");
  write("FontAsset", "not json");
  EXPECT_EQ(genie::load_asset_template(dir, {"SoundAsset", "a/b.wav"})->name, "Sfx b");
  EXPECT_TRUE(genie::accepts_asset_drop(dir, "WorldAsset"));
  EXPECT_EQ(genie::load_asset_template(dir, {"FontAsset", "f.ttf"})->name, "f") << "the built-in one";
  std::filesystem::remove_all(dir);
}

// â”€â”€ Creating â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€

class AssetDropTest : public genie::test::GenieSessionTest {
 protected:
  void SetUp() override {
    genie::test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
  }

  genie::object* create(const char* cls, const std::string& path, std::optional<std::array<float, 3>> at = {}) {
    auto ref = genie::create_from_asset(*ctx_, "Demo"_key, {cls, path}, {"L"_key, std::nullopt, at});
    return ref ? genie::resolve_object(*ctx_, *ref) : nullptr;
  }
};

TEST_F(AssetDropTest, AnAtlasImageBecomesASpriteAtTheDropPointInOneUndoStep) {
  auto* obj = create("AtlasImage", "art.atlas#hero", std::array<float, 3>{3.0f, 4.0f, 0.0f});
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, ""), "hero");
  auto* sprite = obj->find_component("SpriteComponent"_key);
  ASSERT_NE(sprite, nullptr);
  EXPECT_EQ(sprite->get_as<std::string>("image"_key, ""), "art.atlas#hero");
  EXPECT_EQ(obj->find_component("PoseComponent"_key)->get_as<std::vector<float>>("position"_key),
      (std::vector<float>{3.0f, 4.0f, 0.0f}));
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FALSE(ctx_->editor_manager->undo(*ctx_));
}

TEST_F(AssetDropTest, ASoundBecomesAnAudioSource) {
  auto* obj = create("SoundAsset", "sfx/hit.wav");
  ASSERT_NE(obj, nullptr);
  auto* source = obj->find_component("AudioSourceComponent"_key);
  ASSERT_NE(source, nullptr);
  EXPECT_EQ(source->get_as<std::string>("sound_name"_key, ""), "sfx/hit.wav");
}

TEST_F(AssetDropTest, AScriptFillsASlot) {
  auto* obj = create("ScriptAsset", "scripts/mover.py");
  ASSERT_NE(obj, nullptr);
  auto* scripts = dynamic_cast<genie::script_component*>(obj->find_component("ScriptComponent"_key));
  ASSERT_NE(scripts, nullptr);
  ASSERT_EQ(scripts->slot_count(), 1);
  EXPECT_EQ(scripts->slot(0)->get_as<std::string>("script"_key), "scripts/mover.py");
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(ctx_->editor_manager->redo(*ctx_));
}

TEST_F(AssetDropTest, AKindWithoutATemplateCreatesNothing) {
  EXPECT_EQ(create("WorldAsset", "w.world"), nullptr);
  EXPECT_FALSE(ctx_->editor_manager->undo(*ctx_));
}

TEST_F(AssetDropTest, SnapToGridDropsOnATileCentreOrCorner) {
  ctx_->editor_manager->set_snap_to_grid(true);
  const genie::view_2d view{.size = {200.0f, 200.0f}};
  // 18 and 14 units from the camera: the centre of the default 32 unit cell.
  auto ref = genie::drop_asset_at(*ctx_, "Demo"_key, {"AtlasImage", "art.atlas#hero"}, view, {118.0f, 114.0f});
  ASSERT_TRUE(ref);
  auto* obj = genie::resolve_object(*ctx_, *ref);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->find_component("PoseComponent"_key)->get_as<std::vector<float>>("position"_key),
      (std::vector<float>{16.0f, 16.0f, 0.0f}));
}
