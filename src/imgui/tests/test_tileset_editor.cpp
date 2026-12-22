// MIT License © 2026 Binary Dice Games
/// @file test_tileset_editor.cpp
/// @brief The Inspector's TilesetEditor element (spec/51_tileset_editor).
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/tileset_definition.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/tileset_editor.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>
#include <imgui/imgui_renderer.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;
using ojson = nlohmann::ordered_json;

namespace {

constexpr const char* kPath = "tilesets/set.tileset";
constexpr const char* kMeta = R"({"toolchain": "tileset", "terrains": [{"name": "grass"}, {"name": "water"}]})";

class TilesetEditorTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    namespace fs = std::filesystem;
    src_ = fs::temp_directory_path() / "genie_tileset_editor_test";
    fs::remove_all(src_);
    fs::create_directories(src_ / "tilesets");
    meta_ = src_ / "tilesets/set.meta";
    std::ofstream(meta_) << kMeta;
    ctx_->asset_manager->set_source_dir(src_);

    // Two grass tiles and a water tile; no atlas, so the tiles draw as plain cells.
    genie::tileset_definition def;
    std::string error;
    ASSERT_TRUE(genie::parse_tileset(R"({"format": 1, "atlas": "textures/none.atlas",
        "groups": [{"id": 1, "name": "grass", "kind": "Terrain"}, {"id": 2, "name": "water", "kind": "Terrain"}],
        "tiles": [{"id": 1, "image": "grass", "group": 1}, {"id": 2, "image": "grass2", "group": 1},
                  {"id": 3, "image": "water", "group": 2}],
        "next_tile_id": 4, "next_group_id": 3})",
        def, error)) << error;
    fs::create_directories(ctx_->resource_dir / "tilesets");
    ASSERT_TRUE(genie::baked::write_file(
        ctx_->resource_dir / kPath, genie::baked::encode_tileset(def), error)) << error;
    ASSERT_TRUE(ctx_->asset_manager->load_sync(kPath, "TilesetAsset"_key));

    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(ImTextureID{1});

    node_ = dynamic::instantiate<wish::ui_element>("wish"_key, "TilesetEditor"_key);
    (*node_)["tileset"_key] = std::string{kPath};
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_);
    test::GenieSessionTest::TearDown();
    std::filesystem::remove_all(src_);
  }

  void frame(float x, float y, bool left, bool right = false) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = ImVec2(x, y);
    io.MouseDown[ImGuiMouseButton_Left] = left;
    io.MouseDown[ImGuiMouseButton_Right] = right;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({600.0f, 900.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
    left_ = ImGui::GetCursorScreenPos().x;
    genie::render_tileset_editor(renderer_, *node_, *ctx_);
    ImGui::End();
    ImGui::EndFrame();
  }

  void click(float x, float y, bool right = false) {
    frame(x, y, false);
    frame(x, y, !right, right);
    frame(x, y, false);
  }

  ojson meta() const {
    std::ifstream in(meta_);
    return ojson::parse(in);
  }

  std::string meta_text() const {
    std::ifstream in(meta_);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  /// Clicks down the window at the first tile's x until a tile is painted;
  /// @return the y it was found at, or -1.
  float find_first_tile() {
    for (float y = 0.0f; y < 880.0f; y += 5.0f) {
      click(left_ + 40.0f, y);
      if (meta().contains("tiles") && meta()["tiles"].contains("grass"))
        return y;
    }
    return -1.0f;
  }

  std::filesystem::path src_;
  std::filesystem::path meta_;
  ImGuiContext* imgui_ = nullptr;
  wish::imgui_renderer renderer_;
  std::shared_ptr<wish::ui_element> node_;
  float left_ = 0.0f;
};

TEST_F(TilesetEditorTest, DrawsAFrameWithoutProblems) {
  frame(-1.0f, -1.0f, false);
  frame(-1.0f, -1.0f, false);
  EXPECT_EQ(meta_text(), kMeta) << "looking changes nothing";
}

TEST_F(TilesetEditorTest, LeftClickPaintsTheBrushOnATileAndRightClickClearsIt) {
  frame(-1.0f, -1.0f, false);
  const float y = find_first_tile();
  ASSERT_GE(y, 0.0f) << "no tile hit";
  EXPECT_EQ(meta()["tiles"]["grass"]["properties"]["collision"], "Full");
  EXPECT_FALSE(meta()["tiles"].contains("water"));
  click(left_ + 40.0f, y, /*right=*/true);
  EXPECT_EQ(meta()["tiles"]["grass"]["properties"], ojson::object());
}

TEST_F(TilesetEditorTest, TheAmbientOccluderToolPaintsFull) {
  frame(-1.0f, -1.0f, false);
  // The sixth tool button of the row at the window's top.
  const float pitch = 34.0f + ImGui::GetStyle().ItemSpacing.x;
  click(left_ + 5.0f * pitch + 17.0f, 25.0f);
  ASSERT_GE(find_first_tile(), 0.0f) << "no tile hit";
  EXPECT_EQ(meta()["tiles"]["grass"]["properties"], (ojson{{"ambient_occluder", "Full"}}));
  frame(-1.0f, -1.0f, false); // draws the overlay
}

TEST_F(TilesetEditorTest, ADragPaintsSeveralTilesAsOneUndoStep) {
  frame(-1.0f, -1.0f, false);
  const std::string before = meta_text();
  const float y = find_first_tile();
  ASSERT_GE(y, 0.0f);
  // Scan along the tile row for where each of the first two tiles starts
  // (the scan down the window changed the tile size slider on its way).
  while (ctx_->editor_manager->undo(*ctx_)) {
  }
  float x0 = -1.0f, x1 = -1.0f;
  for (float x = left_; x < left_ + 300.0f && x1 < 0.0f; x += 4.0f) {
    click(x, y);
    const auto tiles = meta()["tiles"];
    if (x0 < 0.0f && tiles.contains("grass"))
      x0 = x;
    if (tiles.contains("grass2"))
      x1 = x;
  }
  ASSERT_GE(x1, 0.0f);
  while (ctx_->editor_manager->undo(*ctx_)) {
  }
  ASSERT_EQ(meta_text(), before);
  frame(-1.0f, -1.0f, false);
  frame(x0 + 4.0f, y, false);
  frame(x0 + 4.0f, y, true);
  frame(x1 + 4.0f, y, true);
  frame(x1 + 4.0f, y, false);
  EXPECT_TRUE(meta()["tiles"].contains("grass"));
  EXPECT_TRUE(meta()["tiles"].contains("grass2"));
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(meta_text(), before) << "one undo reverts the whole stroke";
}

TEST_F(TilesetEditorTest, ABakedTilesetWithNoSourceGetsADefinitionSourceOnTheFirstEdit) {
  std::filesystem::remove(meta_);
  frame(-1.0f, -1.0f, false);
  const auto json = src_ / "tilesets/set.tileset.json";
  bool painted = false;
  for (float y = 0.0f; y < 880.0f && !painted; y += 5.0f) {
    click(left_ + 40.0f, y);
    painted = std::filesystem::exists(json);
  }
  ASSERT_TRUE(painted) << "no tile hit";
  // The scan may have hit a group header first, which paints the group.
  auto has_collision = [&] {
    std::ifstream in(json);
    const ojson written = ojson::parse(in);
    for (const char* list : {"tiles", "groups"})
      for (const auto& e : written[list])
        if (e.contains("properties") && e["properties"].contains("collision"))
          return true;
    return false;
  };
  EXPECT_TRUE(has_collision());
  EXPECT_TRUE(std::filesystem::exists(meta_)) << "the .meta now names the definition";
  while (ctx_->editor_manager->undo(*ctx_)) {
  }
  EXPECT_FALSE(has_collision()) << "undo restores the definition";
}

TEST_F(TilesetEditorTest, ATilesetWithoutAGeneratorMetaIsNotPainted) {
  std::ofstream(meta_) << R"({"toolchain": "tileset_definition", "sources": []})";
  const std::string before = meta_text();
  frame(-1.0f, -1.0f, false);
  for (float y = 0.0f; y < 880.0f; y += 5.0f)
    click(left_ + 40.0f, y);
  EXPECT_EQ(meta_text(), before);
}

} // namespace
