// MIT License © 2026 Binary Dice Games
//
// Tilemap drawing in the deferred geometry pass (spec/30_tilemaps/DESIGN.md
// sections 4.2, 4.4, 6.5), checked through mock_deferred_renderer.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>

#include <algorithm>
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
  void write_assets(const std::string& grid = R"({"tile_size": [16, 16]})") {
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
    const bison::key_t map_class{tile_sprite_ ? "TileSpriteComponent" : "TilemapComponent"};
    std::shared_ptr<genie::tilemap_component> map;
    if (tile_sprite_)
      map = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, map_class);
    else
      map = dynamic::instantiate<genie::tilemap_component>("genie"_key, map_class);
    map->set_tileset("tilesets/t.tileset");
    paint(*map);
    obj->set_component(map_class, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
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
    if (uses_camera()) {
      // A Game view renders through the scene's camera (spec/49 DESIGN 3.2):
      // orthographic_size 100 on the 200 px viewport is zoom 1.
      auto cam_obj = genie::object::create("Camera");
      auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
      pose->set_position(camera_at_.x, camera_at_.y);
      cam_obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
      auto cam = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
      (*cam)["orthographic_size"_key] = 100.0f;
      (*cam)["perspective"_key] = camera_perspective_;
      (*cam)["perspective_lean"_key] = 0.5f; // upright tiles must not lean even so
      (*cam)["view_direction"_key] = bison::key_t{camera_direction_};
      if (camera_side_ || camera_isometric_)
        (*cam)["view_pitch"_key] = bison::key_t{camera_side_ ? "Side" : "Isometric"};
      cam_obj->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam)});
      lyr->add_object("Camera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(cam_obj)});
    }
    (*sc)["cell_size"_key] = 16.0f;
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
    if (uses_camera())
      (*vp)["game_view"_key] = true;
    renderer_ = std::make_unique<mock_deferred_renderer>();
    ImGui::NewFrame();
    ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(*renderer_, *vp, *gs_);
    ImGui::End();
    ImGui::EndFrame();
    return test::geometry_quads(*renderer_, 200.0f, 200.0f);
  }

  /// Bounds, relative to the image, of what the collider overlay draws in
  /// @p color on a 200x200 Scene view @p view (0 top, 1 front, 2 from the
  /// west, 3 isometric) centred on @p camera; inverted when it draws nothing.
  genie::rect collider_bounds(int32_t view, genie::vec2 camera, ImU32 color = kStaticCollider) {
    gs_->editor_manager->set_show_physics_overlay(true);
    auto vp = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp)["width"_key] = int32_t{200};
    (*vp)["height"_key] = int32_t{200};
    (*vp)["scene"_key] = std::string{"TilemapScene"};
    (*vp)["view"_key] = view;
    (*vp)["camera_position"_key] = std::vector<float>{camera.x, camera.y};
    renderer_ = std::make_unique<mock_deferred_renderer>();
    genie::rect out{{1e9f, 1e9f}, {-1e9f, -1e9f}};
    ImGui::NewFrame();
    ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    genie::render_viewport(*renderer_, *vp, *gs_);
    for (const ImDrawVert& v : ImGui::GetWindowDrawList()->VtxBuffer) {
      if (v.col != color) // the transparent fringe of a line is another color
        continue;
      out.min = {std::min(out.min.x, v.pos.x - origin.x), std::min(out.min.y, v.pos.y - origin.y)};
      out.max = {std::max(out.max.x, v.pos.x - origin.x), std::max(out.max.y, v.pos.y - origin.y)};
    }
    ImGui::End();
    ImGui::EndFrame();
    return out;
  }

  /// @p got is the box (@p x0, @p y0)..(@p x1, @p y1), but for the line width.
  static void expect_box(const genie::rect& got, float x0, float y0, float x1, float y1) {
    EXPECT_NEAR(got.min.x, x0, 2.0f);
    EXPECT_NEAR(got.min.y, y0, 2.0f);
    EXPECT_NEAR(got.max.x, x1, 2.0f);
    EXPECT_NEAR(got.max.y, y1, 2.0f);
  }

  /// `write_assets()` with tile 1 solid.
  void write_solid_assets() {
    write_assets();
    write("tilesets/solid.tileset", genie::test::baked_tileset(R"({"atlas": "textures/tiles.atlas",
        "grid": {"tile_size": [16, 16]}, "next_tile_id": 2,
        "tiles": [{"id": 1, "image": "a", "properties": {"collision": "Full"}}]})"));
    wait_loaded("tilesets/solid.tileset", "TilesetAsset"_key);
  }

  static constexpr ImU32 kStaticCollider = IM_COL32(80, 230, 110, 255);
  static constexpr ImU32 kDynamicCollider = IM_COL32(255, 150, 40, 255);

  int geometry_draws() const {
    int n = 0;
    for (const auto& d : renderer_->draws)
      n += d.pass_index == 0;
    return n;
  }

  /// > 0 adds a camera with this `"perspective"` at @ref camera_at_ and
  /// renders a Game view through it.
  float camera_perspective_ = 0.0f;
  /// Other than "North" also adds the camera.
  std::string camera_direction_ = "North";
  genie::vec2 camera_at_{};

  bool uses_camera() const {
    return camera_perspective_ > 0.0f || camera_direction_ != "North" || camera_side_ || camera_isometric_;
  }
  bool camera_side_ = false;      ///< A volume scene seen from the side.
  bool camera_isometric_ = false; ///< Seen along the cells' diagonals (spec/61).
  bool tile_sprite_ = false; ///< build_scene() makes a TileSpriteComponent.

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
/// draws that also sample a receiver's image.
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
    if (desc->blend_mode == genie::gpu_blend_mode::Erase)
      ++n.erase;
    else if (desc->blend_mode == genie::gpu_blend_mode::Max)
      ++(r.stamps_receivers(*desc) ? n.receive : n.ground);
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
  tile_sprite_ = true; // upright tiles
  build_scene(
      [](genie::tilemap_component& m) {
        m["cast_shadows"_key] = true;
        m["sort_per_tile"_key] = true; // per-tile walls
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
  tile_sprite_ = true; // upright tiles
  build_scene(
      [](genie::tilemap_component& m) {
        m["cast_shadows"_key] = true;
        m["sort_per_tile"_key] = true; // per-tile walls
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
  tile_sprite_ = true; // upright tiles
  build_scene(
      [](genie::tilemap_component& m) {
        m["sort_per_tile"_key] = true; // per-tile walls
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

// ── Ground perspective (spec/49_fake_perspective/DESIGN.md) ──────────────────

namespace {
/// The Game view the perspective tests render through: camera (24, 24), zoom 1.
genie::view_2d perspective_view(float strength) {
  return genie::view_2d{{24.0f, 24.0f}, 1.0f, {200.0f, 200.0f}, {}, strength, 0.5f}; // the camera's default lean
}

void expect_near(ImVec2 got, genie::vec2 want, const char* what) {
  EXPECT_NEAR(got.x, want.x, 0.02f) << what;
  EXPECT_NEAR(got.y, want.y, 0.02f) << what;
}
} // namespace

TEST_F(TilemapRenderTest, PerspectiveFloorTilesFollowTheGroundAndShareVertices) {
  write_assets();
  camera_perspective_ = 0.4f;
  camera_at_ = {24, 24};
  build_scene([](genie::tilemap_component& m) {
    std::vector<tile_coord> cells;
    for (int32_t y = 0; y < 3; ++y)
      for (int32_t x = 0; x < 3; ++x)
        cells.push_back({x, y});
    m.set_tiles(cells, std::vector<int32_t>(cells.size(), 1)); // default: Flat
  });
  auto quads = render();
  ASSERT_EQ(quads.size(), 9u);
  std::sort(quads.begin(), quads.end(), [](const test::captured_quad& a, const test::captured_quad& b) {
    return a.p1.y != b.p1.y ? a.p1.y < b.p1.y : a.p1.x < b.p1.x;
  });
  const genie::view_2d v = perspective_view(0.4f);
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col) {
      const test::captured_quad& q = quads[size_t(row * 3 + col)];
      const float x0 = 16.0f * float(col), y0 = 16.0f * float(row);
      expect_near(q.p1, v.to_screen({x0, y0}), "top-left");
      expect_near(q.p2, v.to_screen({x0 + 16, y0}), "top-right");
      expect_near(q.p3, v.to_screen({x0 + 16, y0 + 16}), "bottom-right");
      expect_near(q.p4, v.to_screen({x0, y0 + 16}), "bottom-left");
      if (col > 0) { // neighbours share their edge exactly: no crack
        const test::captured_quad& left = quads[size_t(row * 3 + col - 1)];
        EXPECT_NEAR(left.p2.x, q.p1.x, 1e-3f);
        EXPECT_NEAR(left.p3.y, q.p4.y, 1e-3f);
      }
      if (row > 0) {
        const test::captured_quad& above = quads[size_t((row - 1) * 3 + col)];
        EXPECT_NEAR(above.p4.x, q.p1.x, 1e-3f);
        EXPECT_NEAR(above.p4.y, q.p1.y, 1e-3f);
      }
    }
  }
  // Farther rows are narrower and shorter than nearer ones.
  EXPECT_LT(quads[0].p2.x - quads[0].p1.x, quads[6].p2.x - quads[6].p1.x);
  EXPECT_LT(quads[0].p4.y - quads[0].p1.y, quads[6].p4.y - quads[6].p1.y);
}

TEST_F(TilemapRenderTest, PerspectiveWallTilesStandOnTheFloorsBottomEdgeAndConnect) {
  write_assets();
  camera_perspective_ = 0.4f;
  camera_at_ = {24, 24};
  tile_sprite_ = true; // upright tiles
  build_scene([](genie::tilemap_component& m) {
    m["sort_per_tile"_key] = true; // per-tile walls
    m.set_tiles({{0, 2}, {1, 2}, {2, 2}}, {1, 1, 1});
  });
  auto quads = render();
  ASSERT_EQ(quads.size(), 3u);
  std::sort(quads.begin(), quads.end(),
      [](const test::captured_quad& a, const test::captured_quad& b) { return a.p1.x < b.p1.x; });
  const genie::view_2d v = perspective_view(0.4f);
  const float bottom = 48.0f; // row 2's bottom edge in the world
  const float scale = v.scale_at(bottom);
  for (int col = 0; col < 3; ++col) {
    const test::captured_quad& q = quads[size_t(col)];
    const float x0 = 16.0f * float(col);
    // The wall's feet are exactly where a floor tile's bottom edge would be.
    expect_near(q.p3, v.to_screen({x0 + 16, bottom}), "bottom-right on the floor line");
    expect_near(q.p4, v.to_screen({x0, bottom}), "bottom-left on the floor line");
    // A billboard: one scale all over, whatever the camera's lean.
    EXPECT_NEAR(q.p3.x - q.p4.x, 16.0f * scale, 0.02f);
    EXPECT_NEAR(q.p4.y - q.p1.y, 16.0f * scale, 0.02f);
    EXPECT_NEAR(q.p2.x - q.p1.x, q.p3.x - q.p4.x, 0.02f);
    EXPECT_NEAR(q.p1.x, q.p4.x, 0.02f);
    if (col > 0) {
      const test::captured_quad& left = quads[size_t(col - 1)];
      EXPECT_NEAR(left.p2.x, q.p1.x, 1e-3f);
      EXPECT_NEAR(left.p2.y, q.p1.y, 1e-3f);
      EXPECT_NEAR(left.p3.x, q.p4.x, 1e-3f);
    }
  }
}

TEST_F(TilemapRenderTest, PerspectiveWallColumnsStayVertical) {
  write_assets();
  camera_perspective_ = 0.4f;
  camera_at_ = {24, 24};
  tile_sprite_ = true; // upright tiles
  build_scene([](genie::tilemap_component& m) {
    m["sort_per_tile"_key] = true; // per-tile walls
    m.set_tiles({{0, 0}, {0, 1}, {0, 2}}, {1, 1, 1}); // a wall left of the camera, running away
  });
  auto quads = render();
  ASSERT_EQ(quads.size(), 3u);
  for (const auto& q : quads)
    EXPECT_NEAR(q.p1.x, q.p4.x, 0.02f) << "upright tiles do not lean";
}

TEST_F(TilemapRenderTest, PerspectiveKeepsShadowsAndUprightHeightsInWorldUnits) {
  write_assets();
  camera_perspective_ = 0.3f;
  tile_sprite_ = true; // upright tiles
  build_scene(
      [](genie::tilemap_component& m) {
        m["cast_shadows"_key] = true;
        m["sort_per_tile"_key] = true; // per-tile walls
        m.set_tiles({{0, 0}, {0, 1}}, {1, 1});
      },
      "Depth", /*shadow_light=*/true);
  auto quads = render();
  ASSERT_EQ(quads.size(), 2u);
  ASSERT_EQ(renderer_->pass_descs.size(), 3u); // geometry, shadow mask, lighting: not skipped
  const shadow_draw_counts n = count_shadow_draws(*renderer_);
  EXPECT_GT(n.ground, 0);
  EXPECT_GT(n.erase, 0);
  EXPECT_GT(n.receive, 0);
  // The lighting pass gets the height above the feet in world units, not
  // pixels: a 16 unit tile is 16 high at its top-left whatever the scale.
  for (const auto& q : quads) {
    EXPECT_FLOAT_EQ(q.v0.upright, 1.0f);
    EXPECT_NEAR(q.v0.height, 16.0f, 0.01f);
  }
}

// -- Turned views (spec/53_view_directions/DESIGN.md) -----------------------

namespace {
struct turned_case {
  const char* name;
  genie::view_heading heading;
  float normal_x, normal_y; ///< Encoded signs of an unflipped flat tile.
};
constexpr turned_case kTurned[] = {{"North", genie::view_heading::north, 1.0f, 1.0f},
    {"East", genie::view_heading::east, 2.0f, -2.0f}, {"South", genie::view_heading::south, -1.0f, -1.0f},
    {"West", genie::view_heading::west, -2.0f, 2.0f}};
} // namespace

TEST_F(TilemapRenderTest, TurnedViewsDrawTheFloorRotated) {
  write_assets();
  camera_at_ = {24, 24};
  for (const float strength : {0.0f, 0.4f}) {
    for (const turned_case& c : kTurned) {
      SCOPED_TRACE(c.name);
      camera_perspective_ = strength;
      camera_direction_ = c.name;
      build_scene([](genie::tilemap_component& m) { m.set_tiles({{2, 0}}, {1}); });
      auto quads = render({24, 24});
      ASSERT_EQ(quads.size(), 1u);
      const genie::view_2d v{{24.0f, 24.0f}, 1.0f, {200.0f, 200.0f}, {}, strength, 0.5f, c.heading};
      expect_near(quads[0].p1, v.to_screen({32, 0}), "top-left");
      expect_near(quads[0].p3, v.to_screen({48, 16}), "bottom-right");
      EXPECT_FLOAT_EQ(quads[0].v0.normal_x, c.normal_x);
      EXPECT_FLOAT_EQ(quads[0].v0.normal_y, c.normal_y);
    }
  }
}

TEST_F(TilemapRenderTest, TurnedViewsStandUprightTilesBackToFront) {
  write_assets();
  camera_at_ = {24, 24};
  for (const turned_case& c : kTurned) {
    SCOPED_TRACE(c.name);
    camera_perspective_ = 0.4f;
    camera_direction_ = c.name;
    tile_sprite_ = true; // upright tiles
    build_scene([](genie::tilemap_component& m) {
      m["sort_per_tile"_key] = true; // per-tile walls
      m.set_tiles({{0, 0}, {2, 2}}, {1, 1});
    });
    auto quads = render({24, 24});
    ASSERT_EQ(quads.size(), 2u);
    for (const test::captured_quad& q : quads) {
      EXPECT_NEAR(q.p3.y, q.p4.y, 0.02f); // the base stays horizontal
      EXPECT_LT(q.p1.y, q.p4.y);          // and the tile stands on it
      EXPECT_LT(q.p4.x, q.p3.x);          // unmirrored
      EXPECT_FLOAT_EQ(q.v0.normal_x, 1.0f);
    }
    EXPECT_LT(quads[0].p4.y, quads[1].p4.y);
  }
}

// -- Direction pages (spec/64_directional_sprites/DESIGN.md section 6) ------

TEST_F(TilemapRenderTest, ATileSpriteShowsThePageOfTheSideTheViewSees) {
  write_assets();
  camera_at_ = {24, 24};
  tile_sprite_ = true;
  // Down is one tile, right two (its own layout, in another chunk too), up
  // and left are filled from them.
  const auto paint = [](genie::tilemap_component& m) {
    m.add_page("car-down");
    m.add_page("car-right");
    m.set_tiles({{1, 1}}, {1}, "car-down");
    m.set_tiles({{1, 1}, {2, 1}, {-1, 1}}, {2, 2, 2}, "car-right");
    m.set_page("car");
  };
  for (const bool per_tile : {false, true}) {
    SCOPED_TRACE(per_tile);
    const auto quads_of = [&](const char* direction) {
      camera_direction_ = direction;
      build_scene(
          [&](genie::tilemap_component& m) {
            m["sort_per_tile"_key] = per_tile;
            paint(m);
          },
          "YSort");
      return render({24, 24}).size();
    };
    EXPECT_EQ(quads_of("North"), 1u);
    EXPECT_EQ(quads_of("East"), 3u) << "an object facing south, seen from the west";
  }
  // Without a page of that direction set nothing changes: a name that is a
  // page is that page.
  camera_direction_ = "East";
  build_scene([&](genie::tilemap_component& m) {
    paint(m);
    m.set_page("car-down");
  });
  EXPECT_EQ(render({24, 24}).size(), 1u);
}

// -- Wall faces (spec/53_view_directions/DESIGN.md sections 3.5, 3.6) -------

namespace {
constexpr genie::face_ref kXWall{genie::tile_face::south, 0};
constexpr genie::face_ref kYWall{genie::tile_face::west, 0};
} // namespace

TEST_F(TilemapRenderTest, FaceOnWallsStandOnTheFloorsEdgeAndShareCorners) {
  write_assets();
  camera_perspective_ = 0.4f;
  camera_at_ = {24, 24};
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, 1}}, {1});                                  // floor
    m.set_tiles({{1, 0}, {2, 0}}, {2, 2}, std::nullopt, kXWall); // on the line y = 16
    // On the line x = 16, the face the camera (to its right) sees.
    m.set_tiles({{0, 1}}, {1}, std::nullopt, {genie::tile_face::east, 0});
  });
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 4u); // the floor, then far to near
  const genie::view_2d v = perspective_view(0.4f);
  // The two walls of the line: in screen order (they draw toward the camera column).
  if (quads[1].p1.x > quads[2].p1.x)
    std::swap(quads[1], quads[2]);
  expect_near(quads[1].p4, v.to_screen({16, 16}), "left foot on the floor line");
  expect_near(quads[1].p3, v.to_screen({32, 16}), "right foot on the floor line");
  EXPECT_NEAR(quads[1].p2.x, quads[2].p1.x, 1e-3f); // neighbours share an edge
  EXPECT_NEAR(quads[1].p3.y, quads[2].p4.y, 1e-3f);
  // The side wall runs from the X wall's left corner toward the viewer; its
  // image starts at the near end, as seen from outside its block.
  const test::captured_quad& side = quads[3];
  expect_near(side.p3, v.to_screen({16, 16}), "the shared corner on the ground");
  expect_near(side.p4, v.to_screen({16, 32}), "the near end");
  EXPECT_NEAR(side.p2.x, quads[1].p1.x, 1e-3f); // and at its top
  EXPECT_NEAR(side.p2.y, quads[1].p1.y, 1e-3f);
}

TEST_F(TilemapRenderTest, SideWallsOnlyShowUnderPerspectiveAndFromTheirViews) {
  write_assets();
  camera_at_ = {24, 24};
  const auto paint = [](genie::tilemap_component& m) {
    // Left of the camera: its east face is the one turned to the camera.
    m.set_tiles({{0, 0}}, {1}, std::nullopt, {genie::tile_face::east, 0});
  };
  build_scene(paint);
  EXPECT_EQ(render({24, 24}).size(), 0u); // edge on in an ortho north view
  camera_perspective_ = 0.4f;
  build_scene(paint);
  EXPECT_EQ(render({24, 24}).size(), 1u);
  camera_perspective_ = 0.0f;
  camera_direction_ = "East"; // an east face points away from this view
  build_scene(paint);
  EXPECT_EQ(render({24, 24}).size(), 0u);
  camera_direction_ = "West";
  build_scene(paint);
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 1u); // face on
  EXPECT_NEAR(quads[0].p3.y, quads[0].p4.y, 0.02f);
  EXPECT_NEAR(quads[0].p3.x - quads[0].p4.x, 16.0f, 0.02f);
  EXPECT_LT(quads[0].uv1.x, quads[0].uv3.x); // as painted
}

TEST_F(TilemapRenderTest, StackedWallsStandOnEachOtherAndOtherSidesAreNotDrawn) {
  write_assets();
  camera_at_ = {24, 24};
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, 1}}, {1}, std::nullopt, kXWall);
    m.set_tiles({{1, 1}}, {1}, std::nullopt, {genie::tile_face::south, 1});
    m.set_tiles({{1, 1}}, {1}, std::nullopt, {genie::tile_face::north, 0}); // faces away
  });
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 2u);
  EXPECT_NEAR(quads[0].p4.y - quads[1].p4.y, 16.0f, 0.02f); // level 1 above level 0
  EXPECT_LT(quads[0].uv1.x, quads[0].uv3.x);
  EXPECT_LT(quads[1].uv1.x, quads[1].uv3.x);
}

TEST_F(TilemapRenderTest, WallsOfAYSortedVolumeMapAreTheirOwnEntries) {
  write_assets();
  camera_at_ = {24, 24};
  camera_perspective_ = 0.4f;
  build_scene(
      [](genie::tilemap_component& m) {
        m.set_tiles({{1, 1}}, {1});
        m.set_tiles({{1, 2}}, {1}, std::nullopt, kXWall);
        m.set_tiles({{1, 0}}, {1}, std::nullopt, kXWall);
      },
      "YSort");
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 3u);
  EXPECT_LT(quads[1].p4.y, quads[2].p4.y); // far wall before near wall
}

// -- Side view (spec/55_side_view/DESIGN.md) ---------------------------------

TEST_F(TilemapRenderTest, SideViewShowsFacingFacesByHeightWhateverTheirDepth) {
  write_assets();
  camera_at_ = {24, 56}; // the front row: nothing is in front of it
  camera_side_ = true;
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, 0}}, {1}, std::nullopt, kXWall);
    m.set_tiles({{1, 3}}, {1}, std::nullopt, {genie::tile_face::south, 2});
    m.set_tiles({{2, 1}}, {1}, std::nullopt, {genie::tile_face::east, 0}); // edge on
  });
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 2u);
  // Zoom 1, camera height 0 mid screen: level 0 spans 84..100, level 2 52..68.
  EXPECT_NEAR(quads[0].p4.y, 100.0f, 0.05f);
  EXPECT_NEAR(quads[0].p1.y, 84.0f, 0.05f);
  EXPECT_NEAR(quads[1].p4.y, 68.0f, 0.05f);
  EXPECT_NEAR(quads[0].p4.x, 92.0f, 0.05f);
  EXPECT_NEAR(quads[0].p3.x, 108.0f, 0.05f);
}

TEST_F(TilemapRenderTest, SideViewHidesTheDepthRowsInFrontOfTheCamera) {
  write_assets();
  camera_at_ = {24, 24}; // depth row 1
  camera_side_ = true;
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, 0}}, {1}, std::nullopt, kXWall);
    m.set_tiles({{1, 3}}, {1}, std::nullopt, {genie::tile_face::south, 2});
  });
  const auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 1u);
  EXPECT_NEAR(quads[0].p4.y, 100.0f, 0.05f);
}

TEST_F(TilemapRenderTest, SideViewPerspectiveShowsSideFacesAndShrinksFarRows) {
  write_assets();
  camera_at_ = {24, 24};
  camera_side_ = true;
  camera_perspective_ = 0.3f;
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, -3}}, {1}, std::nullopt, kXWall);
    m.set_tiles({{3, 1}}, {1}, std::nullopt, {genie::tile_face::west, 0});
  });
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 2u);
  EXPECT_LT(quads[0].p3.x - quads[0].p4.x, 16.0f); // the far face is smaller
  EXPECT_GT(std::abs(quads[1].p3.x - quads[1].p4.x), 0.5f); // the side face has width
}

// -- Isometric view (spec/61_isometric_view/DESIGN.md) -----------------------

TEST_F(TilemapRenderTest, IsometricFloorTilesAreDiamondsTwiceAsWideAsHigh) {
  write_assets();
  camera_at_ = {24, 24};
  camera_isometric_ = true;
  const float d = 16.0f * 0.70710678f; // half a diamond's width
  struct direction_case {
    const char* name;
    genie::vec2 image_right; ///< On-screen way of the tile image's +x.
    float normal;            ///< Its encoded normal signs (magnitude).
  };
  const direction_case cases[] = {
      {"North", {d, d / 2}, 3.0f}, {"East", {d, -d / 2}, 4.0f}, {"South", {-d, -d / 2}, 3.0f}, {"West", {-d, d / 2}, 4.0f}};
  for (const direction_case& c : cases) {
    SCOPED_TRACE(c.name);
    camera_direction_ = c.name;
    build_scene([](genie::tilemap_component& m) { m.set_tiles({{1, 1}}, {1}); });
    auto quads = render({24, 24});
    ASSERT_EQ(quads.size(), 1u);
    const test::captured_quad& q = quads[0];
    EXPECT_NEAR(q.p2.x - q.p1.x, c.image_right.x, 0.05f);
    EXPECT_NEAR(q.p2.y - q.p1.y, c.image_right.y, 0.05f);
    // Centred on the camera, which stands on the cell's middle.
    EXPECT_NEAR((q.p1.x + q.p3.x) / 2, 100.0f, 0.05f);
    EXPECT_NEAR((q.p1.y + q.p3.y) / 2, 100.0f, 0.05f);
    EXPECT_FLOAT_EQ(std::abs(q.v0.normal_x), c.normal);
    EXPECT_FLOAT_EQ(std::abs(q.v0.normal_y), c.normal);
  }
}

TEST_F(TilemapRenderTest, IsometricBlocksShowTheirTwoNearSidesAtFullHeight) {
  write_assets();
  camera_at_ = {24, 24};
  camera_isometric_ = true;
  build_scene([](genie::tilemap_component& m) {
    using genie::tile_face;
    m.set_tiles({{1, 1}}, {1}); // floor, under the block
    for (const tile_face f : {tile_face::north, tile_face::east, tile_face::south, tile_face::west})
      m.set_tiles({{1, 1}}, {1}, std::nullopt, {f, 0});
    m.set_tiles({{1, 1}}, {2}, std::nullopt, {tile_face::floor, 1}); // the block's top
  });
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 4u); // floor, south and east sides, top
  genie::view_2d v;
  v.camera = {24, 24};
  v.size = {200, 200};
  v.pitch = genie::view_pitch::isometric;
  v.heading = genie::view_heading::north_west;
  const genie::vec2 nearest = v.to_screen({32, 32}), left = v.to_screen({16, 32}), right = v.to_screen({32, 16});
  int south = 0, east = 0;
  for (int i = 1; i < 3; ++i) {
    const test::captured_quad& q = quads[i];
    EXPECT_NEAR(q.p4.y - q.p1.y, 16.0f, 0.05f); // heights are not foreshortened
    EXPECT_LT(q.p4.x, q.p3.x);                  // not mirrored
    if (q.p4.x < nearest.x - 1.0f) {
      ++south;
      expect_near(q.p4, left, "south side, left foot");
      expect_near(q.p3, nearest, "south side, right foot");
    } else {
      ++east;
      expect_near(q.p4, nearest, "east side, left foot");
      expect_near(q.p3, right, "east side, right foot");
    }
  }
  EXPECT_EQ(south, 1);
  EXPECT_EQ(east, 1);
  // The top lies on the sides, one cell up.
  const genie::vec2 far_corner = v.to_screen({16, 16});
  EXPECT_NEAR(quads[3].p1.x, far_corner.x, 0.05f);
  EXPECT_NEAR(quads[3].p1.y, far_corner.y - 16.0f, 0.05f);
}

TEST_F(TilemapRenderTest, IsometricViewsDrawEveryTileOnScreenAndNoneFarOff) {
  write_assets();
  camera_isometric_ = true;
  for (const char* direction : {"North", "East", "South", "West"}) {
    SCOPED_TRACE(direction);
    camera_direction_ = direction;
    camera_at_ = {0, 0};
    constexpr int32_t kHalf = 96; // well past the margin kept for tall tiles
    build_scene([](genie::tilemap_component& m) {
      std::vector<tile_coord> cells;
      for (int32_t y = -kHalf; y < kHalf; ++y)
        for (int32_t x = -kHalf; x < kHalf; ++x)
          cells.push_back({x, y});
      m.set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
    });
    const auto quads = render({0, 0});
    // Drawn quads that reach the viewport cover it: their area is the
    // diamond's, w * h / 2.
    int on_screen = 0;
    for (const auto& q : quads) {
      const auto [x0, x1] = std::minmax({q.p1.x, q.p2.x, q.p3.x, q.p4.x});
      const auto [y0, y1] = std::minmax({q.p1.y, q.p2.y, q.p3.y, q.p4.y});
      on_screen += x1 > 0 && x0 < 200 && y1 > 0 && y0 < 200;
    }
    const float area = 22.627f * 11.314f / 2.0f;
    EXPECT_GE(on_screen, static_cast<int>(200.0f * 200.0f / area));
    EXPECT_LT(quads.size(), static_cast<size_t>(kHalf * kHalf * 2)); // chunks outside are culled
  }
}

TEST_F(TilemapRenderTest, IsometricPerspectiveKeepsWallsOnTheFloor) {
  write_assets();
  camera_at_ = {24, 24};
  camera_isometric_ = true;
  camera_perspective_ = 0.4f;
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, 1}}, {1});
    m.set_tiles({{1, 1}}, {1}, std::nullopt, kXWall);
  });
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 2u);
  // The floor image's bottom-left and bottom-right corners are the wall's feet.
  EXPECT_NEAR(quads[1].p4.x, quads[0].p4.x, 0.02f);
  EXPECT_NEAR(quads[1].p4.y, quads[0].p4.y, 0.02f);
  EXPECT_NEAR(quads[1].p3.x, quads[0].p3.x, 0.02f);
  EXPECT_NEAR(quads[1].p3.y, quads[0].p3.y, 0.02f);
}

TEST_F(TilemapRenderTest, IsometricUprightTilesStandUnturned) {
  write_assets();
  camera_at_ = {24, 24};
  camera_isometric_ = true;
  tile_sprite_ = true;
  build_scene([](genie::tilemap_component& m) {
    m["sort_per_tile"_key] = true;
    m.set_tiles({{2, 2}, {0, 0}}, {1, 1});
  });
  auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 2u);
  for (const auto& q : quads) {
    EXPECT_NEAR(q.p3.x - q.p4.x, 16.0f, 0.05f);
    EXPECT_NEAR(q.p4.y - q.p1.y, 16.0f, 0.05f);
    EXPECT_NEAR(q.p3.y, q.p4.y, 0.02f);
    EXPECT_FLOAT_EQ(q.v0.normal_x, 1.0f);
  }
  EXPECT_LT(quads[0].p4.y, quads[1].p4.y); // far to near
}

// -- Ambient occlusion (spec/60_tilemap_ambient_occlusion/DESIGN.md) ---------

namespace {

/// A 3x3 floor with a wall along its middle row's north side, and a wall of
/// the same map standing on it further left.
void paint_corner(genie::tilemap_component& m) {
  for (int32_t y = 0; y < 3; ++y)
    for (int32_t x = 0; x < 3; ++x)
      m.set_tiles({{x, y}}, {1});
  m.set_tiles({{1, 0}}, {2}, std::nullopt, kXWall);
  m.set_tiles({{0, 1}}, {2}, std::nullopt, {genie::tile_face::east, 0});
}

void enable_ao(genie::tilemap_component& m) {
  m["ambient_occlusion"_key] = true;
}

bool is_band(const test::captured_quad& q) {
  return q.v0.r == 0.0f && q.v0.g == 0.0f && q.v0.b == 0.0f;
}

bool inside(ImVec2 p, ImVec2 lo, ImVec2 hi) {
  return p.x > lo.x - 0.05f && p.y > lo.y - 0.05f && p.x < hi.x + 0.05f && p.y < hi.y + 0.05f;
}

} // namespace

TEST_F(TilemapRenderTest, AmbientOcclusionAddsBandsToTheSameDraw) {
  write_assets();
  build_scene(paint_corner);
  const auto off = render({24, 24});
  const int off_draws = geometry_draws();
  const std::vector<uint8_t> off_bytes = renderer_->draws.at(0).vertex_bytes;
  EXPECT_TRUE(std::none_of(off.begin(), off.end(), is_band));

  // The settings alone change nothing.
  build_scene([](genie::tilemap_component& m) {
    paint_corner(m);
    m["ao_strength"_key] = 1.0f;
  });
  render({24, 24});
  EXPECT_EQ(renderer_->draws.at(0).vertex_bytes, off_bytes);

  build_scene([](genie::tilemap_component& m) {
    paint_corner(m);
    enable_ao(m);
  });
  auto on = render({24, 24});
  EXPECT_EQ(geometry_draws(), off_draws);
  // Without its bands the draw is the one without the feature; a band lies on
  // the tile before it, on the same texels.
  size_t i = 0;
  const test::captured_quad* tile = nullptr;
  for (const auto& q : on) {
    if (!is_band(q)) {
      ASSERT_LT(i, off.size());
      EXPECT_EQ(q.p1.x, off[i].p1.x);
      EXPECT_EQ(q.p3.y, off[i].p3.y);
      EXPECT_EQ(q.uv1.x, off[i].uv1.x);
      tile = &q;
      ++i;
      continue;
    }
    ASSERT_NE(tile, nullptr);
    EXPECT_EQ(q.albedo, tile->albedo);
    for (const ImVec2 p : {q.p1, q.p2, q.p3, q.p4})
      EXPECT_TRUE(inside(p, tile->p1, tile->p3));
    const float along = (q.p1.x - tile->p1.x) / (tile->p3.x - tile->p1.x);
    EXPECT_NEAR(q.uv1.x, tile->uv1.x + (tile->uv3.x - tile->uv1.x) * along, 1e-5f);
  }
  EXPECT_EQ(i, off.size());
  EXPECT_GT(on.size(), off.size());
}

TEST_F(TilemapRenderTest, AmbientOcclusionFollowsARoundBlock) {
  write_assets();
  auto column = [](genie::tilemap_component& m, const char* shape) {
    for (int32_t y = 0; y < 3; ++y)
      for (int32_t x = 0; x < 3; ++x)
        m.set_tiles({{x, y}}, {1});
    genie::block_ref block;
    block.shape = *genie::parse_block_shape(shape);
    block.color = 1;
    m.set_blocks({{1, 1}}, 0, block);
    enable_ao(m);
  };
  auto bands = [&](const char* shape) {
    build_scene([&](genie::tilemap_component& m) { column(m, shape); });
    const auto quads = render({24, 24});
    // On the block: after the first quad without a tile's image.
    size_t floor = 0, block = 0;
    bool on_block = false;
    for (const auto& q : quads) {
      if (is_band(q))
        ++(on_block ? block : floor);
      else
        on_block = q.uv1.x == q.uv3.x;
    }
    return std::pair{floor, block};
  };
  const auto [cube_floor, cube_side] = bands("cube");
  EXPECT_EQ(cube_floor, 8u); // four edges, four corners
  EXPECT_EQ(cube_side, 1u);
  const auto [round_floor, round_sides] = bands("cylinder");
  EXPECT_GT(round_floor, 16u);
  EXPECT_GT(round_sides, 2u); // each piece of the side that is seen, at its foot
}

TEST_F(TilemapRenderTest, AmbientOcclusionCarriesTheMapsAlphaAndSkipsGlowingMaps) {
  write_assets();
  auto bands = [&](float alpha, float emissive) {
    build_scene([&](genie::tilemap_component& m) {
      paint_corner(m);
      enable_ao(m);
      m["color"_key] = std::vector<float>{1.0f, 1.0f, 1.0f, alpha};
      m["emissive"_key] = emissive;
    });
    float strongest = 0.0f;
    for (const auto& q : render({24, 24}))
      if (is_band(q))
        strongest = std::max(strongest, q.v0.a);
    return strongest;
  };
  EXPECT_NEAR(bands(1.0f, 0.0f), 0.75f, 1.0f / 255.0f); // the inner corner at strength 0.5
  EXPECT_NEAR(bands(0.5f, 0.0f), 0.375f, 1.0f / 255.0f); // 8-bit alpha
  EXPECT_NEAR(bands(1.0f, 1.0f), 0.0f, 1e-5f);
}

TEST_F(TilemapRenderTest, AmbientOcclusionFollowsTheFloorInTurnedAndPerspectiveViews) {
  write_assets();
  camera_at_ = {24, 24};
  // Cell (1, 1) lies between (16, 16) and (32, 32); its inner corner is (16, 16).
  for (const std::string direction : {"North", "East", "South", "West"})
    for (const float perspective : {0.0f, 0.4f}) {
      camera_direction_ = direction;
      camera_perspective_ = perspective;
      build_scene([](genie::tilemap_component& m) {
        paint_corner(m);
        enable_ao(m);
      });
      genie::view_2d v = perspective_view(perspective);
      v.heading = direction == "East" ? genie::view_heading::east
          : direction == "South"      ? genie::view_heading::south
          : direction == "West"       ? genie::view_heading::west
                                      : genie::view_heading::north;
      const genie::vec2 corner = v.to_screen({16, 16});
      int found = 0;
      for (const auto& q : render({24, 24}))
        found += is_band(q) && std::abs(q.p1.x - corner.x) < 0.05f && std::abs(q.p1.y - corner.y) < 0.05f &&
            std::abs(q.v0.a - 0.75f) < 1.0f / 255.0f;
      EXPECT_GE(found, 1) << direction << " " << perspective;
    }
}

TEST_F(TilemapRenderTest, AmbientOcclusionStaysOnTheCellOfAnOversizedImage) {
  write_assets();
  camera_at_ = {24, 24};
  camera_perspective_ = 0.2f;
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, 1}}, {1});
    m.set_tiles({{1, 0}}, {3}, std::nullopt, kXWall); // two cells tall
    enable_ao(m);
    m["ao_radius"_key] = 0.5f;
  });
  const auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 4u); // each with one band along the shared line
  const auto wall = std::find_if(quads.begin(), quads.end(), [](const auto& q) {
    return !is_band(q) && q.v0.v == 0.0f && std::abs(q.uv1.x - 0.5f) < 1e-4f;
  });
  ASSERT_NE(wall, quads.end());
  const auto& band = *(wall + 1);
  ASSERT_TRUE(is_band(band));
  EXPECT_NEAR(band.p4.y, band.p3.y, 0.05f);
  const float top = std::min(band.p1.y, band.p3.y), bottom = std::max(band.p1.y, band.p3.y);
  EXPECT_NEAR(bottom, wall->p4.y, 0.05f);
  // Half a cell of the image's two.
  EXPECT_NEAR(bottom - top, (wall->p4.y - wall->p1.y) * 0.25f, 0.6f);
}

TEST_F(TilemapRenderTest, AmbientOcclusionFollowsAnIsometricView) {
  write_assets();
  camera_at_ = {24, 24};
  camera_isometric_ = true;
  build_scene([](genie::tilemap_component& m) {
    m.set_tiles({{1, 1}}, {1});
    m.set_tiles({{1, 0}}, {2}, std::nullopt, kXWall);
    enable_ao(m);
    m["ao_radius"_key] = 0.5f;
  });
  const auto quads = render({24, 24});
  ASSERT_EQ(quads.size(), 4u); // the floor and the wall, each with one band
  // Both bands start on the line the two share, which runs down and right.
  genie::view_2d v;
  v.camera = {24, 24};
  v.size = {200, 200};
  v.pitch = genie::view_pitch::isometric;
  v.heading = genie::view_heading::north_west;
  const genie::vec2 a = v.to_screen({16, 16}), b = v.to_screen({32, 16});
  for (const size_t i : {size_t{1}, size_t{3}}) {
    ASSERT_TRUE(is_band(quads[i]));
    int on_a = 0, on_b = 0;
    for (const ImVec2 p : {quads[i].p1, quads[i].p2, quads[i].p3, quads[i].p4}) {
      on_a += std::abs(p.x - a.x) < 0.05f && std::abs(p.y - a.y) < 0.05f;
      on_b += std::abs(p.x - b.x) < 0.05f && std::abs(p.y - b.y) < 0.05f;
    }
    EXPECT_EQ(on_a, 1);
    EXPECT_EQ(on_b, 1);
  }
}

// -- Collider overlay (spec/09_editor/DESIGN.md "Collider overlay") ----------

TEST_F(TilemapRenderTest, CollidersOfAFloorSceneLieOnTheFloorInEveryView) {
  write_solid_assets();
  build_scene([](genie::tilemap_component& m) {
    m.set_tileset("tilesets/solid.tileset");
    m.set_tiles({{0, 0}, {1, 0}}, {1, 1}); // x 0..32, y 0..16
  });
  render({24, 24}); // resolves the map's tileset
  expect_box(collider_bounds(0, {24, 24}), 76, 76, 108, 92);
  // From the side the floor is seen edge on, not as blocks standing on it.
  expect_box(collider_bounds(1, {24, 24}), 76, 100, 108, 100);
  expect_box(collider_bounds(2, {24, 24}), 76, 100, 92, 100);
  expect_box(collider_bounds(3, {24, 24}), 88.7f, 83, 122.6f, 100);
}

TEST_F(TilemapRenderTest, CollidersOfAVerticalSceneStandAtTheirDepthInEveryView) {
  write_solid_assets();
  build_scene([](genie::tilemap_component& m) {
    m.set_tileset("tilesets/solid.tileset");
    m.set_tiles({{1, 0}}, {1}, std::nullopt, kXWall); // x 16..32, heights 0..16, row 0
  });
  (*gs_->scene_manager->find("TilemapScene"_key))["physics_plane"_key] = "Vertical"_key;
  render({24, 8});
  // On the painted face, the row's near edge (y = 16).
  expect_box(collider_bounds(0, {24, 8}), 92, 92, 108, 108);
  expect_box(collider_bounds(1, {24, 8}), 92, 84, 108, 100);
  // Along the plane: edge on, in the middle of the row.
  expect_box(collider_bounds(2, {24, 8}), 100, 84, 100, 100);
  // Another depth row is focused.
  EXPECT_LT(collider_bounds(1, {24, 24}).max.x, 0.0f);
}

TEST_F(TilemapRenderTest, ColliderOverlayShowsWallsAndUpperFloors) {
  write_solid_assets();
  build_scene([](genie::tilemap_component& m) {
    m.set_tileset("tilesets/solid.tileset");
    m.set_tiles({{1, 0}}, {1}, std::nullopt, kXWall); // on the line y = 16
  });
  render({24, 24});
  const genie::rect wall = collider_bounds(0, {24, 24});
  EXPECT_NEAR(wall.min.x, 92.0f, 2.0f);
  EXPECT_NEAR(wall.max.x, 108.0f, 2.0f);
  EXPECT_NEAR((wall.min.y + wall.max.y) * 0.5f, 92.0f, 1.0f);

  build_scene([](genie::tilemap_component& m) {
    m.set_tileset("tilesets/solid.tileset");
    m.set_tiles({{0, 0}}, {1}, std::nullopt, {genie::tile_face::floor, 2});
  });
  render({24, 24});
  // Two levels, 32 units, above its place on the ground.
  expect_box(collider_bounds(0, {24, 24}), 76, 44, 92, 60);
  expect_box(collider_bounds(1, {24, 24}), 76, 68, 92, 68);
}

TEST_F(TilemapRenderTest, ColliderOverlayShowsBlocksWithoutATileset) {
  build_scene([](genie::tilemap_component& m) {
    m.set_tileset("");
    m["cell_size"_key] = std::vector<float>{16.0f, 16.0f};
    m.set_blocks({{0, 0}}, 2, genie::block_ref{*genie::parse_block_shape("cube")});
  });
  render({24, 24});
  expect_box(collider_bounds(0, {24, 24}), 76, 44, 92, 60); // two levels up
}

TEST_F(TilemapRenderTest, ColliderOverlayShowsTileSprites) {
  write_solid_assets();
  tile_sprite_ = true;
  build_scene([](genie::tilemap_component& m) {
    m.set_tileset("tilesets/solid.tileset");
    m.set_tiles({{0, 0}}, {1});
  });
  render({24, 24});
  expect_box(collider_bounds(0, {24, 24}), 76, 76, 92, 92);
}

TEST_F(TilemapRenderTest, BodiesFollowThePhysicsPlaneInTheColliderOverlay) {
  write_assets();
  build_scene([](genie::tilemap_component&) {});
  auto sc = gs_->scene_manager->find("TilemapScene"_key);
  auto obj = genie::object::create("Body");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(24.0f, 40.0f);
  pose->set_z(30.0f);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto body = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*body)["body_type"_key] = "Dynamic"_key;
  (*body)["width"_key] = 20.0f;
  (*body)["height"_key] = 10.0f;
  obj->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(body)});
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& lyr) {
    lyr.add_object("Body"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  });
  // On the floor plane: 20 x 10 of ground, 30 up.
  expect_box(collider_bounds(0, {24, 40}, kDynamicCollider), 90, 65, 110, 75);
  expect_box(collider_bounds(1, {24, 40}, kDynamicCollider), 90, 70, 110, 70);
  // On the vertical plane: 20 wide and 10 tall about its height.
  (*sc)["physics_plane"_key] = "Vertical"_key;
  expect_box(collider_bounds(0, {24, 40}, kDynamicCollider), 90, 65, 110, 75);
  expect_box(collider_bounds(1, {24, 40}, kDynamicCollider), 90, 65, 110, 75);
  expect_box(collider_bounds(2, {24, 40}, kDynamicCollider), 100, 65, 100, 75);
}
