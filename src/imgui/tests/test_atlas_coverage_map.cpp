// MIT License © 2026 Binary Dice Games
/// @file test_atlas_coverage_map.cpp
/// @brief The Inspector's AtlasCoverageMap element
///        (spec/38_performance_panel section 9).
#include <gtest/gtest.h>

#include "src/editor/atlas_coverage.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/atlas_coverage_map.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "tests/bake_fixture.hpp"

#include <imgui.h>
#include <imgui/imgui_renderer.hpp>

#include <filesystem>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

/// Two 24x24 images side by side in a 64x64 page.
constexpr const char* kManifest = R"({"page_size": 64, "channels": {"albedo": 1, "normal": 1}, "images": [
    {"name": "a", "page": 0, "x": 1, "y": 1, "w": 24, "h": 24},
    {"name": "b", "page": 0, "x": 27, "y": 1, "w": 24, "h": 24}]})";

TEST(AtlasCoverage, CountsSpritePaddingAndUnusedPixels) {
  const auto c = genie::measure_atlas(genie::baked::atlas_from_json(kManifest), 1);
  EXPECT_EQ(c.total_px(), 4096u);
  EXPECT_EQ(c.sprite_px, 2u * 576u);
  EXPECT_EQ(c.padding_px, 2u * (676u - 576u));
  EXPECT_EQ(c.unused_px(), 4096u - 2u * 676u);
  EXPECT_EQ(c.bytes(), 2u * 4096u * 4u); // albedo and normal pages
  EXPECT_EQ(c.unused_bytes(), 2u * 4u * c.unused_px());
}

class AtlasCoverageMapTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    dir_ = std::filesystem::temp_directory_path() / "genie_coverage_map";
    std::filesystem::remove_all(dir_);
    ctx_->resource_dir = dir_;
    test::write_baked_atlas(dir_ / "textures/two.atlas", kManifest);

    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(ImTextureID{1});

    node_ = dynamic::instantiate<wish::ui_element>("wish"_key, "AtlasCoverageMap"_key);
    (*node_)["image"_key] = std::string{"textures/two.atlas#a"};
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_);
    test::GenieSessionTest::TearDown();
    std::filesystem::remove_all(dir_);
  }

  /// One frame; returns the y where the element ended.
  float frame(float x, float y, bool down) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = ImVec2(x, y);
    io.MouseDown[ImGuiMouseButton_Left] = down;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({600.0f, 900.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
    left_ = ImGui::GetCursorScreenPos().x;
    genie::render_atlas_coverage_map(renderer_, *node_, *ctx_);
    const float bottom = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y;
    ImGui::End();
    ImGui::EndFrame();
    return bottom;
  }

  std::filesystem::path dir_;
  ImGuiContext* imgui_ = nullptr;
  wish::imgui_renderer renderer_;
  std::shared_ptr<wish::ui_element> node_;
  float left_ = 0.0f;
};

TEST_F(AtlasCoverageMapTest, ClickingASpriteSelectsIt) {
  const float bottom = frame(-1.0f, -1.0f, false);
  // The page is the last item, 512 px square: image "b" spans x 27..51 and
  // y 1..25 of its 64 px.
  const float scale = 512.0f / 64.0f;
  const float x = left_ + 39.0f * scale, y = bottom - 512.0f + 13.0f * scale;
  frame(x, y, false);
  frame(x, y, true);
  frame(x, y, false);
  ASSERT_TRUE(ctx_->editor_manager->current_asset());
  EXPECT_EQ(ctx_->editor_manager->current_asset()->second, "textures/two.atlas#b");
}

} // namespace
