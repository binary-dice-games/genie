// MIT License © 2026 Binary Dice Games
//
// Tilemap drawing in the deferred geometry pass (spec/30_tilemaps/DESIGN.md
// sections 4.2, 4.4, 6.5), checked through mock_deferred_renderer.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

using namespace bdg::bison;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

using bdg::genie::test::mock_deferred_renderer;
using genie::tile_coord;

namespace {

class TilemapRenderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.Fonts->AddFontDefault();
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    io.MousePos = ImVec2(-10.0f, -10.0f);
    host_ = std::make_unique<test::session_host>(std::make_unique<wish::null_renderer>());
    host_->start();
    gs_ = host_->ctx;
  }

  void TearDown() override {
    host_->stop();
    ImGui::DestroyContext(ctx_);
  }

  void write(const std::string& rel, const std::string& text) {
    auto full = gs_->resource_dir / rel;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream(full, std::ios::trunc) << text;
  }

  void wait_loaded(const std::string& path, bison::key_t klass) {
    gs_->asset_manager->load(path, klass);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
      auto a = gs_->asset_manager->find(path, klass);
      if (a && a->state() != "loading"_key)
        return;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  /// A tileset over a 64 px page with "a" (16x16), "b" (16x16) and "tall"
  /// (16x32), tiles 1, 2, 3, on @p grid.
  void write_assets(const std::string& grid = R"({"orientation": "Orthogonal", "tile_size": [16, 16]})") {
    write("textures/tiles.atlas", genie::test::baked_atlas(R"({"page_size": 64, "channels": {"albedo": 1, "normal": 0}, "images": [
        {"name": "a", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16},
        {"name": "b", "page": 0, "x": 16, "y": 0, "w": 16, "h": 16},
        {"name": "tall", "page": 0, "x": 32, "y": 0, "w": 16, "h": 32}]})"));
    write("tilesets/t.tileset", genie::test::baked_tileset(std::string{R"({"atlas": "textures/tiles.atlas", "grid": )"} + grid +
        R"(, "tiles": [{"id": 1, "image": "a"}, {"id": 2, "image": "b"}, {"id": 3, "image": "tall"}],
        "next_tile_id": 4})"));
    wait_loaded("textures/tiles.atlas", "AtlasAsset"_key);
    wait_loaded("tilesets/t.tileset", "TilesetAsset"_key);
  }

  /// One layer with one tilemap object at the origin, painted by @p paint.
  void build_scene(const std::function<void(genie::tilemap_component&)>& paint, const std::string& sort_mode = "Depth") {
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*lyr)["sort_mode"_key] = bison::key_t{sort_mode};
    auto obj = genie::object::create("Map");
    auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    map->set_tileset("tilesets/t.tileset");
    paint(*map);
    obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
    lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("tilemap_scene.bin", gs_->resource_dir);
    ASSERT_NE(gs_->scene_manager->load("tilemap_scene.bin", "TilemapScene"_key), nullptr);
  }

  /// Renders a 200x200 viewport centred on @p camera; returns the quads.
  std::vector<test::captured_quad> render(genie::vec2 camera = {0, 0}) {
    auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp)["width"_key] = int32_t{200};
    (*vp)["height"_key] = int32_t{200};
    (*vp)["scene"_key] = std::string{"TilemapScene"};
    (*vp)["camera_position"_key] = std::vector<float>{camera.x, camera.y};
    renderer_ = std::make_unique<mock_deferred_renderer>();
    ImGui::NewFrame();
    ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(*renderer_, *vp, *gs_);
    ImGui::End();
    ImGui::EndFrame();
    return test::geometry_quads(*renderer_, 200.0f, 200.0f);
  }

  void check_hex_order() {
    build_scene([](genie::tilemap_component& m) {
      std::vector<tile_coord> cells;
      for (int32_t y = 3; y >= 0; --y)
        for (int32_t x = 3; x >= 0; --x)
          cells.push_back({x, y});
      m.set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
    });
    auto quads = render({24, 24});
    ASSERT_EQ(quads.size(), 16u);
    for (size_t i = 1; i < quads.size(); ++i)
      EXPECT_LE(quads[i - 1].p4.y, quads[i].p4.y + 0.01f) << i;
  }

  int geometry_draws() const {
    int n = 0;
    for (const auto& d : renderer_->draws)
      n += d.pass_index == 0;
    return n;
  }

  ImGuiContext* ctx_ = nullptr;
  std::unique_ptr<test::session_host> host_;
  genie::context* gs_ = nullptr;
  std::unique_ptr<mock_deferred_renderer> renderer_;
};

} // namespace

TEST_F(TilemapRenderTest, TilemapDrawsOneQuadPerVisibleTile) {
  write_assets();
  build_scene([](genie::tilemap_component& m) {
    std::vector<tile_coord> cells;
    for (int32_t y = 0; y < 2; ++y)
      for (int32_t x = 0; x < 3; ++x)
        cells.push_back({x, y});
    m.set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  });
  auto quads = render({24, 16});
  ASSERT_EQ(quads.size(), 6u);
  // 16 px cells at zoom 1 -> 16 px quads.
  EXPECT_NEAR(quads[0].p2.x - quads[0].p1.x, 16.0f, 0.01f);
  EXPECT_NEAR(quads[0].p4.y - quads[0].p1.y, 16.0f, 0.01f);
}

TEST_F(TilemapRenderTest, TilemapIsOneBatchRun) {
  write_assets();
  build_scene([](genie::tilemap_component& m) { m.set_tiles({{0, 0}, {1, 0}, {2, 0}}, {1, 2, 1}); });
  auto quads = render();
  EXPECT_EQ(quads.size(), 3u);
  EXPECT_EQ(geometry_draws(), 1);
}

TEST_F(TilemapRenderTest, TilemapCullsOffscreenChunks) {
  write_assets();
  build_scene([](genie::tilemap_component& m) { m.set_tiles({{0, 0}, {200, 0}, {201, 0}}, {1, 1, 1}); });
  EXPECT_EQ(render().size(), 1u);
}

TEST_F(TilemapRenderTest, TilemapWaitsForTilesetLoad) {
  // No tileset or atlas on disk: nothing draws, nothing throws.
  build_scene([](genie::tilemap_component& m) { m.set_tiles({{0, 0}}, {1}); });
  EXPECT_TRUE(render().empty());
}

TEST_F(TilemapRenderTest, UnknownTileIdIsSkipped) {
  write_assets();
  build_scene([](genie::tilemap_component& m) { m.set_tiles({{0, 0}, {1, 0}}, {1, 99}); });
  EXPECT_EQ(render().size(), 1u);
}

TEST_F(TilemapRenderTest, OversizedTileAnchoredAndNotCulled) {
  write_assets();
  // "tall" at cell (0, 0) reaches 16 units above the cell; the camera looks
  // only at that overhang (y in [-116, -16] world... the view is 200 tall,
  // centred at y = -110, so its bottom edge is y = -10).
  build_scene([](genie::tilemap_component& m) { m.set_tiles({{0, 0}}, {3}); });
  auto quads = render({8, -110});
  ASSERT_EQ(quads.size(), 1u);
  EXPECT_NEAR(quads[0].p4.y - quads[0].p1.y, 32.0f, 0.01f);
  // Bottom edge at world y = 16 -> screen 100 + 16 + 110 = 226 (below view).
  EXPECT_NEAR(quads[0].p4.y, 226.0f, 0.01f);
}

TEST_F(TilemapRenderTest, IsometricTilesDrawBackToFront) {
  write_assets(R"({"orientation": "Isometric", "tile_size": [16, 8]})");
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{2, 2}, {0, 0}, {1, 0}, {0, 1}, {2, 1}, {1, 2}}, {1, 1, 1, 1, 1, 1});
  });
  auto quads = render({0, 16});
  ASSERT_EQ(quads.size(), 6u);
  for (size_t i = 1; i < quads.size(); ++i)
    EXPECT_LE(quads[i - 1].p4.y, quads[i].p4.y + 0.01f) << i;
}

TEST_F(TilemapRenderTest, HexPointyTilesDrawBackToFront) {
  write_assets(R"({"orientation": "Hexagonal", "tile_size": [16, 16], "hex_side": 8, "stagger_axis": "Y"})");
  check_hex_order();
}

TEST_F(TilemapRenderTest, HexFlatTilesDrawBackToFront) {
  write_assets(R"({"orientation": "Hexagonal", "tile_size": [16, 16], "hex_side": 8, "stagger_axis": "X"})");
  check_hex_order();
}

TEST_F(TilemapRenderTest, YSortLayerDrawsTilesPerTile) {
  write_assets();
  build_scene([](genie::tilemap_component& m) { m.set_tiles({{0, 3}, {1, 0}, {0, 1}}, {3, 1, 1}); }, "YSort");
  auto quads = render({16, 32});
  ASSERT_EQ(quads.size(), 3u);
  for (size_t i = 1; i < quads.size(); ++i)
    EXPECT_LE(quads[i - 1].p4.y, quads[i].p4.y + 0.01f) << i;
  // One run: per-tile entries of one atlas page still batch.
  EXPECT_EQ(geometry_draws(), 1);
}
