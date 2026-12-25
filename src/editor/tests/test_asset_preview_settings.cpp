// MIT License © 2026 Binary Dice Games
//
// The "preview" object of a .meta (spec/63_shader_thumbnails/DESIGN.md
// section 6).
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/editor/asset_preview_settings.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <fstream>

namespace genie = bdg::genie;
using settings = genie::asset_preview_settings;

TEST(AssetPreviewSettingsTest, EveryKeyIsRead) {
  const settings s = genie::parse_asset_preview(R"({"preview": {
      "params": {"amount": [0.5], "tint": [1, 0, 0.5], "mode": 2},
      "textures": {"lut": "textures/lut.png"},
      "frames": 5, "camera_velocity": [12, -3], "image": "textures/a.atlas#b"}})", "x");
  EXPECT_EQ(s.params.at("amount"), std::vector<float>{0.5f});
  EXPECT_EQ(s.params.at("tint"), (std::vector<float>{1.0f, 0.0f, 0.5f}));
  EXPECT_EQ(s.params.at("mode"), std::vector<float>{2.0f});
  EXPECT_EQ(s.textures.at("lut"), "textures/lut.png");
  EXPECT_EQ(s.frames, 5);
  EXPECT_EQ(s.camera_velocity.x, 12.0f);
  EXPECT_EQ(s.camera_velocity.y, -3.0f);
  EXPECT_EQ(s.image, "textures/a.atlas#b");
}

TEST(AssetPreviewSettingsTest, FramesAreClamped) {
  EXPECT_EQ(genie::parse_asset_preview(R"({"preview": {"frames": 0}})", "x").frames, 1);
  EXPECT_EQ(genie::parse_asset_preview(R"({"preview": {"frames": 1e12}})", "x").frames, settings::kMaxFrames);
}

TEST(AssetPreviewSettingsTest, BadEntriesAreLeftOut) {
  for (const char* text : {"", "[]", "not json", "{}", R"({"preview": 3})"})
    EXPECT_TRUE(genie::parse_asset_preview(text, "x").params.empty()) << text;
  const settings s = genie::parse_asset_preview(R"({"preview": {"params": {"a": "b", "c": [1, "d"], "e": [1]},
      "textures": {"t": 1}, "frames": "many", "camera_velocity": [1], "image": 4, "other": 1}})", "x");
  EXPECT_EQ(s.params.size(), 1u);
  EXPECT_TRUE(s.textures.empty());
  EXPECT_FALSE(s.frames);
  EXPECT_EQ(s.camera_velocity.x, 0.0f);
  EXPECT_TRUE(s.image.empty());
}

TEST(AssetPreviewSettingsTest, OnlyDeclaredNamesOfTheRightSizeAreKept) {
  settings s;
  s.params = {{"a", {1.0f}}, {"b", {1.0f}}, {"c", {1.0f}}};
  s.textures = {{"t", "x"}, {"u", "y"}};
  s.keep_declared({{"a", 1}, {"b", 3}}, {"t"}, "x");
  EXPECT_EQ(s.params, (std::map<std::string, std::vector<float>>{{"a", {1.0f}}}));
  EXPECT_EQ(s.textures, (std::map<std::string, std::string>{{"t", "x"}}));
}

TEST(AssetPreviewSettingsTest, APresetsOwnValuesWinOverItsBases) {
  genie::test::session_host host{std::make_unique<bdg::wish::null_renderer>()};
  host.start();
  genie::context& gs = *host.ctx;
  gs.asset_manager->set_source_dir({});
  EXPECT_TRUE(genie::read_asset_preview(gs, "fx/preset.postfx", "fx/base.postfx").params.empty());

  const auto dir = gs.resource_dir / "sources";
  std::filesystem::create_directories(dir / "fx");
  gs.asset_manager->set_source_dir(dir);
  EXPECT_TRUE(genie::read_asset_preview(gs, "fx/preset.postfx", "fx/base.postfx").params.empty());
  std::ofstream(dir / "fx/base.meta") << R"({"preview": {"params": {"a": [1], "b": [1]}, "frames": 3}})";
  std::ofstream(dir / "fx/preset.meta") << R"({"preview": {"params": {"b": [2]}}})";
  const settings s = genie::read_asset_preview(gs, "fx/preset.postfx", "fx/base.postfx");
  EXPECT_EQ(s.params, (std::map<std::string, std::vector<float>>{{"a", {1.0f}}, {"b", {2.0f}}}));
  EXPECT_EQ(s.frames, 3);
  host.stop();
}
