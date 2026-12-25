// MIT License © 2026 Binary Dice Games
/// @file test_world_view.cpp
/// @brief The World panel's WorldEditor element (docs/worlds.md).
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/world_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/world_commands.hpp"
#include "src/editor/scene_preview.hpp"
#include "src/imgui/scene_preview_cache.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/imgui/world_view.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>
#include <imgui/imgui_renderer.hpp>

#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/render/png_encode.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;
using bdg::genie::vec2;

namespace {

constexpr const char* kPath = "worlds/main.world";

class WorldEditorTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    ASSERT_TRUE(genie::save_world(*ctx_, kPath, {}));
    ctx_->editor_manager->set_world_path(kPath);
    imgui_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1200.0f, 700.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.ConfigInputTrickleEventQueue = false;
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(ImTextureID{1});
    node_ = dynamic::instantiate<wish::ui_element>("wish"_key, "WorldEditor"_key);
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_);
    test::GenieSessionTest::TearDown();
  }

  void frame(vec2 mouse, bool left) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = ImVec2(mouse.x, mouse.y);
    io.MouseDown[ImGuiMouseButton_Left] = left;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({1200.0f, 700.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
    // The map is what is left below the bar and the fields.
    const ImVec2 at = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    const float rows = 2.0f * ImGui::GetFrameHeightWithSpacing();
    middle_ = {at.x + size.x * 0.5f, at.y + rows + (size.y - rows) * 0.5f};
    genie::render_world_editor(renderer_, *node_, *ctx_);
    ImGui::End();
    ImGui::EndFrame();
  }

  /// Screen position of a map point in the view an empty world starts with.
  vec2 on_screen(vec2 map) const { return middle_ + map * 0.5f; }

  void drag(vec2 from, vec2 to) {
    frame(on_screen(from), false);
    frame(on_screen(from), true);
    frame(on_screen((from + to) * 0.5f), true);
    frame(on_screen(to), true);
    frame(on_screen(to), false);
    frame(on_screen(to), false);
  }

  const genie::world_definition& world() {
    data_ = genie::load_world(*ctx_, kPath)->data();
    return *data_;
  }

  ImGuiContext* imgui_ = nullptr;
  wish::imgui_renderer renderer_;
  std::shared_ptr<wish::ui_element> node_;
  std::shared_ptr<const genie::world_definition> data_;
  vec2 middle_{};
};

TEST_F(WorldEditorTest, DraggingDrawsMovesAndResizesBounds) {
  frame({-1.0f, -1.0f}, false);
  drag({0.0f, 0.0f}, {325.0f, 190.0f});
  ASSERT_EQ(world().scenes.size(), 1u);
  EXPECT_EQ(world().scenes[0].position, (vec2{0.0f, 0.0f}));
  EXPECT_EQ(world().scenes[0].size, (vec2{320.0f, 192.0f})) << "snapped to the grid of 32";

  drag({160.0f, 96.0f}, {-32.0f, 96.0f});
  EXPECT_EQ(world().scenes[0].position, (vec2{-192.0f, 0.0f}));
  EXPECT_EQ(world().scenes[0].size, (vec2{320.0f, 192.0f}));

  drag({-192.0f, 96.0f}, {-256.0f, 96.0f}); // its left edge
  EXPECT_EQ(world().scenes[0].position, (vec2{-256.0f, 0.0f}));
  EXPECT_EQ(world().scenes[0].size, (vec2{384.0f, 192.0f}));
  EXPECT_EQ(world().scenes[0].origin, (vec2{-64.0f, 0.0f}));

  EXPECT_EQ(ctx_->editor_manager->undo_depth(), 3u) << "one step per gesture";
  ctx_->editor_manager->undo(*ctx_);
  frame({-1.0f, -1.0f}, false);
  EXPECT_EQ(world().scenes[0].size, (vec2{320.0f, 192.0f}));
}

TEST_F(WorldEditorTest, AClickOnlySelectsAndADoubleClickOpensTheScene) {
  genie::world_definition w;
  genie::world_scene s;
  s.scene = "scenes/cave.scene";
  s.position = {-100.0f, -100.0f};
  s.size = {200.0f, 200.0f};
  w.scenes = {s};
  genie::load_world(*ctx_, kPath)->set_data(w);
  frame({-1.0f, -1.0f}, false);
  frame(middle_, false);
  frame(middle_, true);
  frame(middle_, false);
  EXPECT_EQ(ctx_->editor_manager->open_scene_request().first, 0u);
  frame(middle_, true);
  frame(middle_, false);
  EXPECT_EQ(ctx_->editor_manager->open_scene_request().first, 1u);
  EXPECT_EQ(ctx_->editor_manager->open_scene_request().second, "scenes/cave.scene");
  EXPECT_EQ(world(), w);
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), 0u);
}

// ── The Scene view ───────────────────────────────────────────────────────────

TEST_F(WorldEditorTest, TheSceneViewOutlinesTheBoundsInTheWorldsPlane) {
  const auto sc = ctx_->scene_manager->create("Demo"_key);
  ctx_->editor_manager->set_active_scene("Demo"_key);
  ctx_->editor_manager->mark_saved("Demo"_key, "demo.scene");
  genie::world_definition w;
  genie::world_scene s;
  s.scene = "demo.scene";
  s.position = {1000.0f, 0.0f};
  s.size = {200.0f, 100.0f};
  s.origin = {-100.0f, -50.0f};
  w.scenes = {s};

  // The box a view draws, or nullopt when it draws nothing.
  auto drawn = [&](genie::world_plane plane, genie::view_pitch pitch) -> std::optional<bdg::genie::rect> {
    w.plane = plane;
    genie::load_world(*ctx_, kPath)->set_data(w);
    genie::view_2d view;
    view.size = {400.0f, 400.0f};
    view.camera = {0.0f, 0.0f};
    view.zoom = 1.0f;
    view.pitch = pitch;
    ImGui::NewFrame();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const int before = dl->VtxBuffer.Size;
    genie::render_world_bounds(*ctx_, *sc, view, dl);
    std::optional<bdg::genie::rect> box;
    for (int i = before; i < dl->VtxBuffer.Size; ++i) {
      const ImVec2 p = dl->VtxBuffer[i].pos;
      if (!box)
        box = bdg::genie::rect{{p.x, p.y}, {p.x, p.y}};
      box->min = {std::min(box->min.x, p.x), std::min(box->min.y, p.y)};
      box->max = {std::max(box->max.x, p.x), std::max(box->max.y, p.y)};
    }
    ImGui::EndFrame();
    return box;
  };
  using genie::view_pitch;
  using genie::world_plane;
  for (const auto& [plane, pitch] : {std::pair{world_plane::floor, view_pitch::top}, {world_plane::side, view_pitch::side}}) {
    const auto box = drawn(plane, pitch);
    ASSERT_TRUE(box);
    EXPECT_NEAR(box->min.x, 100.0f, 3.0f) << "in the scene's own coordinates";
    EXPECT_NEAR(box->max.x, 300.0f, 3.0f);
    EXPECT_NEAR(box->min.y, 150.0f, 3.0f);
    EXPECT_NEAR(box->max.y, 250.0f, 3.0f);
  }
  EXPECT_FALSE(drawn(world_plane::side, view_pitch::top)) << "seen edge on";
  ctx_->editor_manager->set_world_path({});
  EXPECT_FALSE(drawn(world_plane::floor, view_pitch::top));
}

TEST_F(WorldEditorTest, NeighboursAreDrawnWithThePictureOfTheViewsDirection) {
  using genie::view_heading;
  const auto sc = ctx_->scene_manager->create("Demo"_key);
  ctx_->editor_manager->set_active_scene("Demo"_key);
  ctx_->editor_manager->mark_saved("Demo"_key, "demo.scene");
  genie::world_definition w;
  genie::world_scene here, next;
  here.scene = "demo.scene";
  here.size = next.size = {200.0f, 100.0f};
  next.scene = "next.scene";
  next.position = {200.0f, 0.0f};
  w.scenes = {here, next};

  std::ofstream(ctx_->resource_dir / "next.scene") << "scene";
  genie::test::mock_deferred_renderer gpu;
  for (int i = 0; i < 10; ++i) { // all from above, then a side world's two
    const bool side = i >= 8;
    const auto heading = !side ? static_cast<view_heading>(i) : i == 8 ? view_heading::north : view_heading::south;
    w.plane = side ? genie::world_plane::side : genie::world_plane::floor;
    genie::load_world(*ctx_, kPath)->set_data(w);
    // A picture that reaches past the scene on every side.
    genie::rect area{{1e6f, 1e6f}, {-1e6f, -1e6f}};
    for (const vec2 p : {vec2{0, 0}, vec2{200, 0}, vec2{200, 100}, vec2{0, 100}}) {
      const vec2 q = genie::to_scene_preview(p, w.plane, heading);
      area = {{std::min(area.min.x, q.x - 10), std::min(area.min.y, q.y - 10)},
          {std::max(area.max.x, q.x + 10), std::max(area.max.y, q.y + 10)}};
    }
    const std::vector<uint8_t> rgba(32 * 32 * 4, 255);
    const auto png = genie::tag_scene_preview(genie::encode_png_rgba(rgba.data(), 32, 32, 128), {area, w.plane});
    const std::string file = genie::scene_preview_file((ctx_->resource_dir / "next.scene").string(), heading);
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    // Newer than the last one of this name.
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(i));

    genie::view_2d view;
    view.size = {900.0f, 900.0f};
    view.heading = heading;
    view.pitch = side ? genie::view_pitch::side : genie::is_diagonal(heading) ? genie::view_pitch::isometric : genie::view_pitch::top;
    std::vector<ImDrawVert> drawn;
    for (int n = 0; n < 500 && (drawn.empty() || ctx_->scene_previews->busy()); ++n) {
      ImGui::NewFrame();
      ImDrawList* dl = ImGui::GetForegroundDrawList();
      const int before = dl->VtxBuffer.Size;
      genie::render_world_neighbours(gpu, *ctx_, *sc, view, false, dl);
      drawn.assign(dl->VtxBuffer.begin() + before, dl->VtxBuffer.end());
      ImGui::EndFrame();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_FALSE(drawn.empty()) << i;
    // Drawn as it was taken: neither turned nor skewed, whatever the heading.
    const vec2 origin = view.to_screen({200.0f, 0.0f}); // of the next scene
    for (const ImDrawVert& v : drawn) {
      const vec2 in_picture{area.min.x + v.uv.x * (area.max.x - area.min.x),
          area.min.y + v.uv.y * (area.max.y - area.min.y)};
      EXPECT_NEAR(v.pos.x, origin.x + in_picture.x, 0.01f) << i;
      EXPECT_NEAR(v.pos.y, origin.y + in_picture.y, 0.01f) << i;
    }
  }
}

TEST_F(WorldEditorTest, AsksForAMissingPreviewByItself) {
  std::filesystem::create_directories(ctx_->resource_dir / "scenes");
  std::ofstream(ctx_->resource_dir / "scenes/a.scene") << "scene";
  genie::world_definition data;
  data.scenes.push_back({});
  data.scenes[0].scene = "scenes/a.scene";
  data.scenes[0].size = {320.0f, 192.0f};
  ASSERT_TRUE(genie::save_world(*ctx_, kPath, data));
  ASSERT_FALSE(ctx_->thumbnails) << "nothing else needed a thumbnail";
  frame({-1.0f, -1.0f}, false);
  frame({-1.0f, -1.0f}, false);
  ASSERT_TRUE(ctx_->thumbnails);
  EXPECT_TRUE(ctx_->thumbnails->busy());
}

TEST_F(WorldEditorTest, ThePreviewOfAWorldShowsItsWholeMapAndChangesNothing) {
  genie::world_definition data;
  data.scenes.resize(2);
  data.scenes[0].scene = "scenes/a.scene";
  data.scenes[0].size = {320.0f, 192.0f};
  data.scenes[1].scene = "scenes/b.scene";
  data.scenes[1].position = {50000.0f, -9000.0f}; // far away, still in the picture
  data.scenes[1].size = {320.0f, 192.0f};
  constexpr const char* kOther = "worlds/other.world"; // not the edited one
  ASSERT_TRUE(genie::save_world(*ctx_, kOther, data));
  const auto preview = dynamic::instantiate<wish::ui_element>("wish"_key, "WorldPreview"_key);
  const auto draw = [&](const char* path, bool left) {
    (*preview)["asset"_key] = std::string{path};
    ImGui::GetIO().MousePos = {200.0f, 100.0f};
    ImGui::GetIO().MouseDown[ImGuiMouseButton_Left] = left;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({400.0f, 400.0f});
    ImGui::Begin("TestWindow", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove);
    genie::render_world_preview(renderer_, *preview, *ctx_);
    const int vertices = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    ImGui::End();
    ImGui::EndFrame();
    return vertices;
  };
  const size_t undo_steps = ctx_->editor_manager->undo_depth();
  draw(kOther, false);
  EXPECT_GT(draw(kOther, true), 0);
  draw(kOther, false);
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), undo_steps);
  EXPECT_EQ(ctx_->editor_manager->world_path(), kPath);
  EXPECT_EQ(genie::load_world(*ctx_, kOther)->data()->scenes[1].position, data.scenes[1].position);
  draw(kPath, false); // no scenes: a message
  draw("worlds/missing.world", false);
}

TEST_F(WorldEditorTest, WithoutAWorldItOnlyOffersToCreateOne) {
  std::filesystem::remove(ctx_->resource_dir / kPath);
  frame({-1.0f, -1.0f}, false);
  frame({-1.0f, -1.0f}, false);
  EXPECT_EQ(ctx_->editor_manager->world_path(), "");
}

} // namespace
