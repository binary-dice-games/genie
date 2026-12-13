// MIT License © 2026 Binary Dice Games
//
// Tilemap drawing in the deferred geometry pass (spec/30_tilemaps/DESIGN.md
// sections 4.2, 4.4, 6.5), checked through mock_deferred_renderer.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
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
    std::ofstream(full, std::ios::binary | std::ios::trunc) << text;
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

  /// One layer with one tilemap object at the origin, painted by @p paint;
  /// with @p shadow_light, also a shadow-casting Point light standing at
  /// floor point (8, -40), 20 units high.
  void build_scene(const std::function<void(genie::tilemap_component&)>& paint, const std::string& sort_mode = "Depth",
      bool shadow_light = false) {
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*lyr)["sort_mode"_key] = bison::key_t{sort_mode};
    auto obj = genie::object::create("Map");
    auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    map->set_tileset("tilesets/t.tileset");
    paint(*map);
    obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
    lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    if (shadow_light) {
      auto light_obj = genie::object::create("Light");
      auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
      pose->set_position(8.0f, -60.0f);
      light_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
      auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
      (*light)["range"_key] = 500.0f;
      (*light)["cast_shadows"_key] = true;
      (*light)["floor_pivot"_key] = std::vector<float>{0.0f, 20.0f};
      light_obj->set_component("LightComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light)});
      lyr->add_object("Light"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(light_obj)});
    }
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

// ── Shadows (spec/33_2d_shadows/DESIGN.md section 5.3) ───────────────────────

namespace {

/// Shadow-pass draws (pass 1) by blend mode; receive stamps are the "max"
/// draws that also sample a receiver's albedo.
struct shadow_draw_counts {
  int ground = 0;
  int receive = 0;
  int erase = 0;
};

shadow_draw_counts count_shadow_draws(const mock_deferred_renderer& r) {
  shadow_draw_counts n;
  for (const auto& d : r.draws) {
    if (d.pass_index != 1)
      continue;
    const genie::gpu_pipeline_desc* desc = r.pipeline_desc(d.pipeline);
    if (!desc)
      continue;
    if (desc->effective_blend() == genie::gpu_blend_mode::Erase)
      ++n.erase;
    else if (desc->effective_blend() == genie::gpu_blend_mode::Max)
      ++(d.textures.size() == 2 ? n.receive : n.ground);
  }
  return n;
}

} // namespace

TEST_F(TilemapRenderTest, FlatTilemapNeverCastsEvenWithCastShadowsOn) {
  write_assets();
  build_scene(
      [](genie::tilemap_component& m) {
        m["cast_shadows"_key] = true; // default surface: Flat
        m.set_tiles({{0, 0}, {0, 1}}, {1, 1});
      },
      "Depth", /*shadow_light=*/true);
  auto quads = render({8, 16});
  ASSERT_EQ(quads.size(), 2u);
  EXPECT_EQ(renderer_->pass_descs.size(), 2u); // geometry, lighting: no shadow pass
  for (const auto& q : quads)
    EXPECT_FLOAT_EQ(q.v0.upright, 0.0f);
}

TEST_F(TilemapRenderTest, UprightTilemapCastsHidesFloorAndShadowsItsOtherTiles) {
  write_assets();
  build_scene(
      [](genie::tilemap_component& m) {
        m["cast_shadows"_key] = true;
        m["shadow_surface"_key] = bison::key_t{"Upright"};
        m.set_tiles({{0, 0}, {0, 1}}, {1, 1});
      },
      "Depth", /*shadow_light=*/true);
  auto quads = render({8, 16});
  ASSERT_EQ(quads.size(), 2u);
  ASSERT_EQ(renderer_->pass_descs.size(), 3u); // geometry, shadow mask, lighting
  const shadow_draw_counts n = count_shadow_draws(*renderer_);
  EXPECT_GT(n.ground, 0);  // the tiles' floor shadows
  EXPECT_GT(n.erase, 0);   // the wall tiles hide floor shadows behind them
  EXPECT_GT(n.receive, 0); // the back tile's shadow climbs the front tile
  // Upright tiles write facing data: the flag, and a height that is 0 at
  // the tile's bottom edge and grows up the tile.
  for (const auto& q : quads) {
    EXPECT_FLOAT_EQ(q.v0.upright, 1.0f);
    EXPECT_GT(q.v0.height, 0.0f); // first vertex: top-left
  }
}

TEST_F(TilemapRenderTest, OneUprightTileNeverShadowsItself) {
  write_assets();
  build_scene(
      [](genie::tilemap_component& m) {
        m["cast_shadows"_key] = true;
        m["shadow_surface"_key] = bison::key_t{"Upright"};
        m.set_tiles({{0, 0}}, {1});
      },
      "Depth", /*shadow_light=*/true);
  render({8, 16});
  ASSERT_EQ(renderer_->pass_descs.size(), 3u);
  const shadow_draw_counts n = count_shadow_draws(*renderer_);
  EXPECT_GT(n.ground, 0);
  EXPECT_EQ(n.receive, 0);
}

TEST_F(TilemapRenderTest, UprightTilemapThatDoesNotCastAddsNoShadowPass) {
  write_assets();
  build_scene(
      [](genie::tilemap_component& m) {
        m["shadow_surface"_key] = bison::key_t{"Upright"};
        m.set_tiles({{0, 0}, {0, 1}}, {1, 1});
      },
      "Depth", /*shadow_light=*/true);
  auto quads = render({8, 16});
  ASSERT_EQ(quads.size(), 2u);
  EXPECT_EQ(renderer_->pass_descs.size(), 2u);
  for (const auto& q : quads)
    EXPECT_FLOAT_EQ(q.v0.upright, 1.0f); // still a standing surface for lighting
}

// ── Mirroring and pages (spec/45_animated_tilemap) ───────────────────────────

TEST_F(TilemapRenderTest, FlippedMapMirrorsQuadsAndNormals) {
  write_assets();
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{0, 0}}, {1});
    (m)["flip_x"_key] = true;
  });
  auto quads = render();
  ASSERT_EQ(quads.size(), 1u);
  // Cell 0 mirrored around the map origin: the local left edge is on the right.
  EXPECT_NEAR(quads[0].p1.x, 100.0f, 0.01f);
  EXPECT_NEAR(quads[0].p2.x, 84.0f, 0.01f);
  EXPECT_FLOAT_EQ(quads[0].v0.normal_x, -1.0f);
  EXPECT_FLOAT_EQ(quads[0].v0.normal_y, 1.0f);
}

TEST_F(TilemapRenderTest, OnlyTheActivePageDraws) {
  write_assets();
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{0, 0}, {1, 0}}, {1, 1});
    m.add_page("one");
    m.set_tiles({{0, 0}}, {2}, "one");
    m.set_page("one");
  });
  EXPECT_EQ(render().size(), 1u);
}
