// MIT License © 2026 Binary Dice Games
//
// The Scene view's tile tool (spec/30_tilemaps/DESIGN.md sections 4.5,
// 6.1): strokes, rectangles, stamps, erase, picker and their undo, driven
// through simulated ImGui mouse input like test_transform_gizmo.cpp.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/editor/block_tools.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

using namespace bdg::bison;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

using genie::tile_coord;

namespace {

constexpr float kCell = 10.0f;

class TileToolTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    imgui_ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    io.MousePos = ImVec2(-1.0f, -1.0f);
  }

  void TearDown() override {
    ImGui::DestroyContext(imgui_ctx_);
    test::GenieSessionTest::TearDown();
  }

  /// Writes the atlas and a tileset of 16 px cells: terrain grass (1, tile 1)
  /// and water (2, tile 2) with all corner transitions (tiles 100+bits),
  /// a 2x2 stamp "house" (group 3, tiles 10-13, anchor bottom-left) and a
  /// one-cell block stamp "crate" (group 4, top 20, south 21, east 22).
  /// Two buildings: "hut" (group 5, tile 30, 2 x 1 cells and 2 levels, no
  /// picture) and "booth" (group 6, tile 31, one cell, drawn).
  /// With @p grass_variants, grass also picks among tiles 200-202.
  void write_tileset(bool grass_variants = false) {
    constexpr int corners = 4;
    auto dir = ctx_->resource_dir;
    std::filesystem::create_directories(dir / "textures");
    std::filesystem::create_directories(dir / "tilesets");
    std::ofstream(dir / "textures/t.atlas", std::ios::binary | std::ios::trunc)
        << genie::test::baked_atlas(
               R"({"page_size": 64, "channels": {"albedo": 1}, "images": [{"name": "x", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16}]})");
    std::string tiles = R"({"id": 1, "image": "x", "group": 1}, {"id": 2, "image": "x", "group": 2})";
    for (int id = 200; grass_variants && id < 203; ++id)
      tiles += ", {\"id\": " + std::to_string(id) + ", \"image\": \"x\", \"group\": 1}";
    for (int bits = 1; bits < (1 << corners) - 1; ++bits) {
      tiles += ", {\"id\": " + std::to_string(100 + bits) + ", \"image\": \"x\", \"corners\": [";
      for (int i = 0; i < corners; ++i)
        tiles += std::string(i ? ", " : "") + ((bits >> i) & 1 ? "2" : "1");
      tiles += "]}";
    }
    for (int i = 0; i < 4; ++i)
      tiles += ", {\"id\": " + std::to_string(10 + i) + ", \"image\": \"x\", \"group\": 3, \"stamp_cell\": [" +
          std::to_string(i % 2) + ", " + std::to_string(i / 2) + "]}";
    tiles += R"(, {"id": 20, "image": "x", "group": 4, "stamp_cell": [0, 0]}, {"id": 21, "image": "x", "group": 4,
        "stamp_cell": [0, 1]}, {"id": 22, "image": "x", "group": 4, "stamp_cell": [1, 1]})";
    tiles += R"(, {"id": 30, "image": "hut", "group": 5}, {"id": 31, "image": "x", "group": 6})";
    bdg::genie::test::write_baked_tileset(dir / "tilesets/t.tileset",
        R"({"atlas": "textures/t.atlas", "grid": {"tile_size": [16, 16]},
          "groups": [{"id": 1, "name": "grass"}, {"id": 2, "name": "water"},
                     {"id": 3, "name": "house", "kind": "Stamp", "size": [2, 2], "variants": [[10, 11, 12, 13]]},
                     {"id": 4, "name": "crate", "kind": "Stamp", "size": [2, 2], "block_depth": 1,
                      "variants": [[20, 0, 21, 22]]},
                     {"id": 5, "name": "hut", "kind": "Building", "box": [2, 1, 2], "variants": [[30]]},
                     {"id": 6, "name": "booth", "kind": "Building", "box": [1, 1, 1], "variants": [[31]]}],
          "tiles": [)" + tiles + "]}");
    for (auto [path, klass] : {std::pair{"textures/t.atlas", "AtlasAsset"_key},
             std::pair{"tilesets/t.tileset", "TilesetAsset"_key}}) {
      ctx_->asset_manager->load(path, klass);
      auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (std::chrono::steady_clock::now() < deadline) {
        auto a = ctx_->asset_manager->find(path, klass);
        if (a && a->state() != "loading"_key)
          break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
  }

  /// One layer with the tilemap "Map" (10-unit cells at the origin) and a
  /// 20x20 mesh object "A" at (150, 150); the tilemap is selected.
  void build_scene() {
    auto map_obj = genie::object::create("Map");
    map_id_ = map_obj->id();
    auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    map->set_tileset("tilesets/t.tileset");
    (*map)["cell_size"_key] = std::vector<float>{kCell, kCell};
    map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
    auto a = genie::object::create("A");
    a_id_ = a->id();
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(-50.0f, -50.0f);
    a->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*mesh)["width"_key] = 20.0f;
    (*mesh)["height"_key] = 20.0f;
    a->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
    lyr->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(a)});
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    (*sc)["cell_size"_key] = kCell; // the scene grid is the map's cell (spec/56_scene_grid)
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    sc->save("tile_tool.scene", ctx_->resource_dir);
    ASSERT_NE(ctx_->scene_manager->load("tile_tool.scene", "TileScene"_key), nullptr);
    vp_ = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
    (*vp_)["width"_key] = int32_t{200};
    (*vp_)["height"_key] = int32_t{200};
    (*vp_)["camera_zoom"_key] = 1.0f;
    (*vp_)["scene"_key] = std::string{"TileScene"};
    ctx_->editor_manager->select(genie::object_ref{"TileScene"_key, map_id_});
    frame(ImVec2(-1.0f, -1.0f));
  }

  genie::tilemap_component& map() {
    auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"TileScene"_key, map_id_});
    return *dynamic_cast<genie::tilemap_component*>(obj->find_component("TilemapComponent"_key));
  }

  void frame(ImVec2 mouse, bool left = false, bool alt = false, bool shift = false) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = mouse;
    io.MouseDown[ImGuiMouseButton_Left] = left;
    io.AddKeyEvent(ImGuiMod_Alt, alt);
    io.AddKeyEvent(ImGuiMod_Shift, shift);
    ImGui::NewFrame();
    if (window_size_.x > 0.0f)
      ImGui::SetNextWindowSize(window_size_);
    ImGui::Begin("W", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
    genie::render_viewport(renderer_, *vp_, *ctx_);
    item_min_ = ImGui::GetItemRectMin();
    const auto& drawn = ImGui::GetWindowDrawList()->VtxBuffer;
    vertices_.assign(drawn.begin(), drawn.end());
    ImGui::End();
    ImGui::EndFrame();
  }

  /// A 400 x 400 view, large enough for the grid gizmo. The window, sized by
  /// its first frame, has to grow with it.
  void enlarge_view() {
    (*vp_)["width"_key] = int32_t{400};
    (*vp_)["height"_key] = int32_t{400};
    window_size_ = ImVec2(440.0f, 440.0f);
  }

  /// Screen position of cell @p c's centre (orthogonal grid).
  ImVec2 cell_screen(tile_coord c) const {
    return ImVec2(item_min_.x + 100.0f + (static_cast<float>(c.x) + 0.5f) * kCell,
        item_min_.y + 100.0f + (static_cast<float>(c.y) + 0.5f) * kCell);
  }

  /// Hover, press, drag through @p path, release.
  void stroke(const std::vector<tile_coord>& path, bool alt = false, bool shift = false) {
    frame(cell_screen(path.front()), false, alt, shift);
    frame(cell_screen(path.front()), true, alt, shift);
    for (size_t i = 1; i < path.size(); ++i)
      frame(cell_screen(path[i]), true, alt, shift);
    frame(cell_screen(path.back()), false, alt, shift);
  }

  void use(genie::tile_tool tool, genie::tile_brush brush) {
    ctx_->editor_manager->set_tile_tool(tool);
    ctx_->editor_manager->set_tile_brush(brush);
  }

  /// A tileset with one 1 x @p rows stamp (group 1).
  static std::shared_ptr<genie::tileset_asset> map_tileset_rows(int rows) {
    auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    genie::tileset_definition def;
    def.atlas = "a.atlas";
    def.grid.tile_size = {16.0f, 16.0f};
    genie::tile_group tower;
    tower.id = 1;
    tower.name = "tower";
    tower.kind = genie::tile_group_kind::Stamp;
    tower.size = {1, rows};
    tower.anchor = {0, rows - 1};
    std::vector<int32_t> layout;
    for (int row = 0; row < rows; ++row) {
      genie::tile_def t;
      t.id = row + 1;
      t.image = "x" + std::to_string(row);
      t.group = 1;
      t.stamp_cell = {0, row};
      def.tiles.push_back(t);
      layout.push_back(t.id);
    }
    tower.variants.push_back(layout);
    def.groups.push_back(tower);
    def.next_group_id = 2;
    def.next_tile_id = rows + 1;
    ts->set_definition(def);
    return ts;
  }

  int painted() {
    int n = 0;
    map().for_each_chunk([&](tile_coord, const int32_t* ids) {
      for (int i = 0; i < genie::kTileChunkCells; ++i)
        n += ids[i] != 0;
    });
    return n;
  }

  ImGuiContext* imgui_ctx_ = nullptr;
  test::mock_deferred_renderer renderer_;
  std::shared_ptr<wish::ui_element> vp_;
  /// The bounds, relative to the view's centre, of what the last frame drew
  /// over the view in the colour @p rgb (0xBBGGRR), if anything.
  std::optional<genie::rect> drawn_in(ImU32 rgb) const {
    std::optional<genie::rect> out;
    for (const ImDrawVert& v : vertices_) {
      if ((v.col & 0xFFFFFFu) != rgb || (v.col >> 24) == 0)
        continue;
      const genie::vec2 p{v.pos.x - item_min_.x - 100.0f, v.pos.y - item_min_.y - 100.0f};
      if (!out)
        out = genie::rect{p, p};
      out->min = {std::min(out->min.x, p.x), std::min(out->min.y, p.y)};
      out->max = {std::max(out->max.x, p.x), std::max(out->max.y, p.y)};
    }
    return out;
  }

  std::vector<ImDrawVert> vertices_; ///< What the last frame drew over the view.
  ImVec2 item_min_{};
  bison::key_t map_id_{};
  bison::key_t a_id_{};
  ImVec2 window_size_{}; ///< Zero: as ImGui sizes it.
};

const genie::tile_brush kTile1{genie::tile_brush::kind_t::tile, 1, -1};
const genie::tile_brush kWater{genie::tile_brush::kind_t::terrain, 2, -1};
const genie::tile_brush kHouse{genie::tile_brush::kind_t::stamp, 3, 0};
const genie::tile_brush kCrate{genie::tile_brush::kind_t::stamp, 4, 0};
const genie::tile_brush kHut{genie::tile_brush::kind_t::building, 5, 0};
const genie::tile_brush kBooth{genie::tile_brush::kind_t::building, 6, 0};

} // namespace

TEST_F(TileToolTest, BrushStrokeIsOneUndoStep) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kTile1);
  stroke({{0, 0}, {1, 0}, {2, 0}, {3, 0}});
  for (int32_t x = 0; x < 4; ++x)
    EXPECT_EQ(map().get_tile({x, 0}), 1) << x;
  ASSERT_TRUE(ctx_->editor_manager->can_undo());
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(painted(), 0);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(TileToolTest, UndoRedoRestoreExactIds) {
  write_tileset();
  build_scene();
  map().set_tiles({{0, 0}, {1, 0}, {2, 0}, {0, 1}, {1, 1}, {2, 1}}, {1, 1, 1, 1, 1, 1});
  use(genie::tile_tool::brush, kWater);
  stroke({{1, 0}});
  std::vector<int32_t> after;
  for (int32_t y = 0; y < 2; ++y)
    for (int32_t x = 0; x < 3; ++x)
      after.push_back(map().get_tile({x, y}));
  EXPECT_EQ(map().get_tile({1, 0}), 2);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  for (int32_t y = 0; y < 2; ++y)
    for (int32_t x = 0; x < 3; ++x)
      EXPECT_EQ(map().get_tile({x, y}), 1);
  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  size_t i = 0;
  for (int32_t y = 0; y < 2; ++y)
    for (int32_t x = 0; x < 3; ++x)
      EXPECT_EQ(map().get_tile({x, y}), after[i++]);
}

TEST_F(TileToolTest, RepaintingACellRerollsItsRandomTile) {
  write_tileset(/*grass_variants=*/true);
  build_scene();
  use(genie::tile_tool::brush, {genie::tile_brush::kind_t::terrain, 1, -1});
  std::set<int32_t> picked;
  for (int i = 0; i < 24; ++i) {
    stroke({{0, 0}});
    picked.insert(map().get_tile({0, 0}));
  }
  EXPECT_GT(picked.size(), 1u);
}

TEST_F(TileToolTest, DraggingBackWithinAStrokeKeepsTheTile) {
  write_tileset(/*grass_variants=*/true);
  build_scene();
  use(genie::tile_tool::brush, {genie::tile_brush::kind_t::terrain, 1, -1});
  for (int i = 0; i < 8; ++i) {
    frame(cell_screen({0, 0}));
    frame(cell_screen({0, 0}), true);
    const int32_t first = map().get_tile({0, 0});
    frame(cell_screen({1, 0}), true);
    frame(cell_screen({0, 0}), true);
    EXPECT_EQ(map().get_tile({0, 0}), first) << i;
    frame(cell_screen({0, 0}));
  }
}

TEST_F(TileToolTest, FastStrokeLeavesNoGaps) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kTile1);
  stroke({{0, 0}, {6, 3}});  // one frame jump
  EXPECT_EQ(map().get_tile({0, 0}), 1);
  EXPECT_EQ(map().get_tile({6, 3}), 1);
  EXPECT_EQ(painted(), 10);  // a 4-connected line of 6 + 3 steps
}

TEST_F(TileToolTest, RectanglePaintsOnRelease) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::rect, kTile1);
  frame(cell_screen({0, 0}));
  frame(cell_screen({0, 0}), true);
  frame(cell_screen({2, 1}), true);
  EXPECT_EQ(painted(), 0);
  frame(cell_screen({2, 1}), false);
  EXPECT_EQ(painted(), 6);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

TEST_F(TileToolTest, StampDragDoesNotOverlap) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kHouse);
  stroke({{0, 1}, {1, 1}, {2, 1}, {3, 1}});
  // Stamps at anchors x = 0 and x = 2; the drag through x = 1 and 3 would
  // have overlapped the previous stamp.
  EXPECT_EQ(painted(), 8);
  EXPECT_TRUE(genie::find_intact_stamp(map(), *map().cached_tileset(), {0, 0}).has_value());
  EXPECT_TRUE(genie::find_intact_stamp(map(), *map().cached_tileset(), {2, 0}).has_value());
}

TEST_F(TileToolTest, EraserRemovesWholeStamp) {
  write_tileset();
  build_scene();
  genie::apply_paint(map(), genie::place_stamp(map(), *map().cached_tileset(), {0, 1}, 3, 0, 0));
  ASSERT_EQ(painted(), 4);
  use(genie::tile_tool::erase, kTile1);
  stroke({{1, 0}});
  EXPECT_EQ(painted(), 0);
}

TEST_F(TileToolTest, ShiftErasesSinglePiece) {
  write_tileset();
  build_scene();
  genie::apply_paint(map(), genie::place_stamp(map(), *map().cached_tileset(), {0, 1}, 3, 0, 0));
  use(genie::tile_tool::erase, kTile1);
  stroke({{1, 0}}, false, /*shift=*/true);
  EXPECT_EQ(painted(), 3);
}

TEST_F(TileToolTest, PickerSelectsGroupOrStamp) {
  write_tileset();
  build_scene();
  genie::apply_paint(map(), genie::place_stamp(map(), *map().cached_tileset(), {0, 1}, 3, 0, 0));
  map().set_tiles({{5, 5}}, {2});
  use(genie::tile_tool::brush, kTile1);
  stroke({{1, 1}}, /*alt=*/true);
  auto brush = ctx_->editor_manager->current_tile_brush();
  EXPECT_EQ(brush.kind, genie::tile_brush::kind_t::stamp);
  EXPECT_EQ(brush.id, 3);
  stroke({{5, 5}}, /*alt=*/true);
  brush = ctx_->editor_manager->current_tile_brush();
  EXPECT_EQ(brush.kind, genie::tile_brush::kind_t::terrain);
  EXPECT_EQ(brush.id, 2);
  EXPECT_EQ(painted(), 5);  // picking paints nothing
}

TEST_F(TileToolTest, LockedLayerIsNotPainted) {
  write_tileset();
  build_scene();
  auto sc = ctx_->scene_manager->find("TileScene"_key);
  sc->for_each_layer_ordered([](bison::key_t, genie::layer& l) { l["locked"_key] = true; });
  use(genie::tile_tool::brush, kTile1);
  stroke({{0, 0}});
  EXPECT_EQ(painted(), 0);
}

TEST_F(TileToolTest, TileToolSuppressesSelectionClick) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kTile1);
  // "A" covers world [-60, -40]; clicking it paints instead of selecting.
  stroke({{-5, -5}});
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->object_id.id, map_id_.id);
  EXPECT_EQ(map().get_tile({-5, -5}), 1);
}

TEST_F(TileToolTest, TransformToolClearsTileTool) {
  ctx_->editor_manager->set_tile_tool(genie::tile_tool::brush);
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  EXPECT_EQ(ctx_->editor_manager->current_tile_tool(), genie::tile_tool::none);
  ctx_->editor_manager->set_tile_tool(genie::tile_tool::fill);
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::none);
  ctx_->editor_manager->set_tile_brush_size(40);
  EXPECT_EQ(ctx_->editor_manager->tile_brush_size(), 9);
}

TEST_F(TileToolTest, FillPaintsConnectedRegion) {
  write_tileset();
  build_scene();
  map().set_tiles({{0, 0}, {1, 0}, {2, 0}, {3, 0}, {0, 1}, {1, 1}}, {1, 1, 1, 2, 1, 1});
  use(genie::tile_tool::fill, genie::tile_brush{genie::tile_brush::kind_t::tile, 2, -1});
  stroke({{0, 0}});
  for (tile_coord c : {tile_coord{0, 0}, tile_coord{2, 0}, tile_coord{1, 1}})
    EXPECT_EQ(map().get_tile(c), 2);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

// -- Painting walls (spec/53_view_directions/DESIGN.md section 4) ------------

TEST_F(TileToolTest, EachViewPaintsItsOwnSlot) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::wall);
  use(genie::tile_tool::brush, kTile1);
  constexpr genie::face_ref south{genie::tile_face::south, 0}, west{genie::tile_face::west, 0};
  constexpr genie::face_ref north{genie::tile_face::north, 0}, east{genie::tile_face::east, 0};
  struct view_case {
    genie::view_heading heading;
    tile_coord slot;
    genie::face_ref at;
    int32_t value;
  };
  const view_case cases[] = {
      {genie::view_heading::north, {2, 1}, south, 1},
      {genie::view_heading::east, {2, 1}, west, 1},
      {genie::view_heading::south, {2, 1}, north, 1},
      {genie::view_heading::west, {2, 1}, east, 1},
  };
  for (const view_case& c : cases) {
    SCOPED_TRACE(genie::view_heading_name(c.heading));
    ctx_->editor_manager->set_view_direction(c.heading);
    // Where cell (2, 1)'s centre is in this view (camera at the origin).
    genie::view_2d view;
    view.heading = c.heading;
    const genie::vec2 p = view.turn_vector({2.5f * kCell, 1.5f * kCell});
    const ImVec2 at(item_min_.x + 100.0f + p.x, item_min_.y + 100.0f + p.y);
    frame(at);
    frame(at, true);
    frame(at);
    EXPECT_EQ(map().get_tile(c.slot, std::nullopt, c.at), c.value);
    ctx_->editor_manager->undo(*ctx_);
    EXPECT_EQ(map().get_tile(c.slot, std::nullopt, c.at), 0);
  }
  EXPECT_EQ(painted(), 0); // no floor tile
}

TEST_F(TileToolTest, AnIsometricViewPaintsTheSideUnderThePointer) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::wall);
  use(genie::tile_tool::brush, kTile1);
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::isometric);
  genie::view_2d view;
  view.pitch = genie::view_pitch::isometric;
  view.heading = genie::view_heading::north_west;
  view.size = {200.0f, 200.0f};
  const auto paint_at = [&](genie::vec2 world) {
    const genie::vec2 p = view.to_screen(world);
    const ImVec2 at(item_min_.x + p.x, item_min_.y + p.y);
    frame(at);
    frame(at, true);
    frame(at);
  };
  // Cell (1, 1) is a diamond: its south side is the left half's, its east side
  // the right half's.
  paint_at({1.2f * kCell, 1.8f * kCell});
  EXPECT_EQ(map().get_tile({1, 1}, std::nullopt, {genie::tile_face::south, 0}), 1);
  EXPECT_EQ(map().get_tile({1, 1}, std::nullopt, {genie::tile_face::east, 0}), 0);
  paint_at({1.8f * kCell, 1.2f * kCell});
  EXPECT_EQ(map().get_tile({1, 1}, std::nullopt, {genie::tile_face::east, 0}), 1);
  // The floor brush paints the diamond under the pointer.
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::floor);
  paint_at({2.5f * kCell, 0.5f * kCell});
  EXPECT_EQ(map().get_tile({2, 0}), 1);
}

TEST_F(TileToolTest, WallStampRisesLevelByLevelAsOneUndoStep) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::wall);
  use(genie::tile_tool::brush, kHouse);
  stroke({{0, 2}});
  const auto at = [&](int32_t cx, int32_t level) {
    return map().get_tile({cx, 2}, std::nullopt, {genie::tile_face::south, level});
  };
  EXPECT_EQ(at(0, 0), 12);
  EXPECT_EQ(at(1, 0), 13);
  EXPECT_EQ(at(0, 1), 10);
  EXPECT_EQ(at(1, 1), 11);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_TRUE(map().faces().empty());
  ctx_->editor_manager->redo(*ctx_);
  EXPECT_EQ(at(1, 1), 11);

  use(genie::tile_tool::erase, kTile1);
  stroke({{0, 2}});
  EXPECT_EQ(at(0, 0), 0);
  EXPECT_EQ(at(0, 1), 0); // the whole column
  EXPECT_EQ(at(1, 1), 11);
}

// Block stamps (spec/62_glb_import/DESIGN.md section 5).
TEST_F(TileToolTest, BlockStampStandsOnTheHoveredCellAsOneUndoStep) {
  write_tileset();
  build_scene();
  map().set_tiles({{2, 2}}, {1});
  const auto crate = [&](tile_coord c, int32_t level = 0) {
    return std::vector<int32_t>{map().get_tile(c, std::nullopt, {genie::tile_face::floor, level + 1}),
        map().get_tile(c, std::nullopt, {genie::tile_face::south, level}),
        map().get_tile(c, std::nullopt, {genie::tile_face::east, level})};
  };
  const std::vector<int32_t> whole{20, 21, 22}, none{0, 0, 0};
  using genie::tile_surface;
  for (const tile_surface surface : {tile_surface::floor, tile_surface::wall, tile_surface::sides}) {
    ctx_->editor_manager->set_tile_surface(surface);
    use(genie::tile_tool::brush, kCrate);
    stroke({{2, 2}});
    EXPECT_EQ(crate({2, 2}), whole);
    EXPECT_EQ(map().get_tile({2, 2}), 1); // the ground stays
    ctx_->editor_manager->undo(*ctx_);
    EXPECT_EQ(crate({2, 2}), none);
    ctx_->editor_manager->redo(*ctx_);
    EXPECT_EQ(crate({2, 2}), whole);
    // With its brush the eraser takes the block and leaves the ground.
    use(genie::tile_tool::erase, kCrate);
    stroke({{2, 2}});
    EXPECT_EQ(crate({2, 2}), none);
    EXPECT_EQ(map().get_tile({2, 2}), 1);
  }

  // Where no block stands it erases the ground, flat stamps whole.
  ctx_->editor_manager->set_tile_surface(tile_surface::floor);
  genie::apply_paint(map(), genie::place_stamp(map(), *map().cached_tileset(), {4, 4}, 3, 0, 0));
  use(genie::tile_tool::erase, kCrate);
  stroke({{4, 4}});
  EXPECT_EQ(map().get_tile({5, 3}), 0);

  use(genie::tile_tool::rect, kCrate);
  stroke({{0, 0}, {2, 1}});
  for (const tile_coord c : {tile_coord{0, 0}, {2, 0}, {0, 1}, {2, 1}})
    EXPECT_EQ(crate(c), whole) << c.x << "," << c.y;
  EXPECT_EQ(crate({3, 1}), none);
}

TEST_F(TileToolTest, AWallTakesItsWholeBlockWhenErasedOrPicked) {
  write_tileset();
  build_scene();
  using genie::tile_face;
  for (const auto& w : genie::place_wall_stamp(*map().cached_tileset(), {2, 2}, genie::view_heading::north, 4, 0, 0))
    map().set_tiles({w.cell}, {w.value}, std::nullopt, w.at);
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::wall);
  use(genie::tile_tool::pick, kTile1);
  stroke({{2, 2}});
  EXPECT_EQ(ctx_->editor_manager->current_tile_brush().id, 4);
  use(genie::tile_tool::erase, kTile1);
  stroke({{2, 2}}, /*alt=*/false, /*shift=*/true);
  EXPECT_EQ(map().get_tile({2, 2}, std::nullopt, {tile_face::south, 0}), 0);
  EXPECT_EQ(map().get_tile({2, 2}, std::nullopt, {tile_face::east, 0}), 22); // one face only
  ctx_->editor_manager->undo(*ctx_);
  stroke({{2, 2}});
  EXPECT_EQ(map().get_tile({2, 2}, std::nullopt, {tile_face::east, 0}), 0);
  EXPECT_EQ(map().get_tile({2, 2}, std::nullopt, {tile_face::floor, 1}), 0);
}

TEST_F(TileToolTest, SideViewPlacesABlockStampOnItsSlice) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::side);
  ctx_->editor_manager->set_tile_slice(genie::tile_axis::row, 3);
  use(genie::tile_tool::brush, kCrate);
  // Column 2, level 1: levels go up from the view's centre.
  stroke({{2, -2}});
  EXPECT_EQ(map().get_tile({2, 3}, std::nullopt, {genie::tile_face::south, 1}), 21);
  EXPECT_EQ(map().get_tile({2, 3}, std::nullopt, {genie::tile_face::east, 1}), 22);
  EXPECT_EQ(map().get_tile({2, 3}, std::nullopt, {genie::tile_face::floor, 2}), 20);
  use(genie::tile_tool::erase, kCrate);
  stroke({{2, -2}});
  EXPECT_EQ(map().get_tile({2, 3}, std::nullopt, {genie::tile_face::east, 1}), 0);
}

TEST_F(TileToolTest, ThreeRowStampWritesThreeLevels) {
  write_tileset();
  const auto ts = map_tileset_rows(3);
  const auto writes = genie::place_wall_stamp(*ts, {0, 0}, genie::view_heading::north, 1, 0, 0);
  ASSERT_EQ(writes.size(), 3u);
  EXPECT_EQ(writes[0].at.level, 2);
  EXPECT_EQ(writes[2].at.level, 0);
}

// -- Top faces (spec/53_view_directions/DESIGN.md section 4.1) ---------------

TEST_F(TileToolTest, PaintsAFloorOneLevelUpAsOneUndoStep) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_tile_level(1);
  use(genie::tile_tool::brush, kTile1);
  constexpr genie::face_ref top{genie::tile_face::floor, 1};
  // Cell (2, 1) one level up is drawn one cell higher on screen.
  const ImVec2 at = cell_screen({2, 0});
  frame(at);
  frame(at, true);
  frame(at);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, top), 1);
  EXPECT_EQ(painted(), 0); // nothing on the ground
  const auto faces = genie::visible_walls(map(), map().chunk_coords(std::nullopt, top), 0.0);
  ASSERT_EQ(faces.size(), 1u);
  EXPECT_TRUE(faces[0].flat());
  EXPECT_FLOAT_EQ(faces[0].top, kCell);
  EXPECT_FLOAT_EQ(faces[0].ground[0].y, kCell);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, top), 0);
}

TEST_F(TileToolTest, TopPaintsTheFaceAboveWithoutChangingLevel) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::top);
  use(genie::tile_tool::brush, kTile1);
  // The top of block (2, 1) on level 0 is drawn one cell higher on screen.
  const ImVec2 at = cell_screen({2, 0});
  frame(at);
  frame(at, true);
  frame(at);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, {genie::tile_face::floor, 1}), 1);
  EXPECT_EQ(painted(), 0);
  EXPECT_EQ(ctx_->editor_manager->tile_level(), 0);
}

// Ramps (spec/54_tilemap_levels DESIGN 4): painted like floors, rising toward
// the chosen side, replacing the cell's floor in one undo step.
TEST_F(TileToolTest, RampReplacesTheFloorAndUndoBringsItBack) {
  write_tileset();
  build_scene();
  constexpr genie::face_ref floor1{genie::tile_face::floor, 1};
  constexpr genie::face_ref ramp1{genie::tile_face::ramp_east, 1};
  map().set_tiles({{2, 1}}, {1}, std::nullopt, floor1);
  ctx_->editor_manager->set_tile_level(1);
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::ramp);
  ctx_->editor_manager->set_tile_ramp_rise(genie::view_heading::east);
  use(genie::tile_tool::brush, kTile1);
  const ImVec2 at = cell_screen({2, 0});
  frame(at);
  frame(at, true);
  frame(at);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, ramp1), 1);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, floor1), 0);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, ramp1), 0);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, floor1), 1);
  ctx_->editor_manager->redo(*ctx_);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, ramp1), 1);
  EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, floor1), 0);
}

TEST_F(TileToolTest, SidesPaintsAllFourFacesOfABlockAsOneUndoStep) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::sides);
  use(genie::tile_tool::brush, kTile1);
  stroke({{2, 1}});
  const auto faces = {genie::tile_face::south, genie::tile_face::west, genie::tile_face::north,
      genie::tile_face::east};
  for (const genie::tile_face face : faces)
    EXPECT_EQ(map().get_tile({2, 1}, std::nullopt, {face, 0}), 1) << genie::tile_face_name(face);
  EXPECT_EQ(painted(), 0);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_TRUE(map().faces().empty());

  // A two-wide, two-row stamp: each face takes one column, rising by level.
  use(genie::tile_tool::brush, kHouse);
  stroke({{0, 2}});
  for (const genie::tile_face face : faces) {
    EXPECT_NE(map().get_tile({0, 2}, std::nullopt, {face, 0}), 0) << genie::tile_face_name(face);
    EXPECT_NE(map().get_tile({0, 2}, std::nullopt, {face, 1}), 0) << genie::tile_face_name(face);
    EXPECT_EQ(map().get_tile({1, 2}, std::nullopt, {face, 0}), 0);
  }
}

// -- Side view (spec/55_side_view/DESIGN.md section 4) -----------------------

TEST_F(TileToolTest, SideViewPaintsFacingFacesByColumnAndHeight) {
  write_tileset();
  build_scene();
  auto sc = ctx_->scene_manager->find("TileScene"_key);
  (*sc)["cell_size"_key] = kCell;
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::side);
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::wall);
  ctx_->editor_manager->set_tile_slice(genie::tile_axis::row, 3);
  use(genie::tile_tool::brush, kTile1);
  // Column 2, level 1: one and a half cells above the screen's middle row.
  const ImVec2 at(item_min_.x + 100.0f + 2.5f * kCell, item_min_.y + 100.0f - 1.5f * kCell);
  frame(at);
  frame(at, true);
  frame(at);
  constexpr genie::face_ref south{genie::tile_face::south, 1};
  EXPECT_EQ(map().get_tile({2, 3}, std::nullopt, south), 1);
  EXPECT_EQ(painted(), 0);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(map().get_tile({2, 3}, std::nullopt, south), 0);
}

namespace {

/// The Scene view's view in 3D mode for the fixture's scene.
genie::view_2d scene_view_3d(ImVec2 item_min, genie::view_pitch pitch) {
  genie::view_2d v{{0.0f, 0.0f}, 1.0f, {200.0f, 200.0f}, {item_min.x, item_min.y}, 0.35f};
  v.pitch = pitch;
  v.horizon = 2.0f * kCell;
  return v;
}

} // namespace

TEST_F(TileToolTest, PerspectiveViewPaintsTheCellUnderThePointer) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_view_perspective(true);
  use(genie::tile_tool::brush, kTile1);
  frame(ImVec2(-1.0f, -1.0f));
  const genie::view_2d v = scene_view_3d(item_min_, genie::view_pitch::top);
  const genie::vec2 screen = v.to_screen({3.5f * kCell, 4.5f * kCell});
  const ImVec2 at(screen.x, screen.y);
  frame(at);
  frame(at, true);
  frame(at);
  EXPECT_EQ(map().get_tile({3, 4}), 1);
  EXPECT_EQ(painted(), 1);
}

TEST_F(TileToolTest, PerspectiveViewPaintsOnTheActiveLevelAndSideRow) {
  write_tileset();
  build_scene();
  auto sc = ctx_->scene_manager->find("TileScene"_key);
  (*sc)["cell_size"_key] = kCell;
  ctx_->editor_manager->set_view_perspective(true);
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::floor);
  ctx_->editor_manager->set_tile_level(2);
  use(genie::tile_tool::brush, kTile1);
  frame(ImVec2(-1.0f, -1.0f));
  genie::view_2d v = scene_view_3d(item_min_, genie::view_pitch::top);
  const genie::vec2 ground{3.5f * kCell, 4.5f * kCell};
  genie::vec2 screen = v.to_screen_raised(ground, {ground.x, ground.y - 2.0f * kCell});
  auto click = [&] {
    const ImVec2 at(screen.x, screen.y);
    frame(at);
    frame(at, true);
    frame(at);
  };
  click();
  EXPECT_EQ(map().get_tile({3, 4}, std::nullopt, {genie::tile_face::floor, 2}), 1);

  // From the side, depth row 2: its facing side is at y = 30.
  ctx_->editor_manager->set_tile_slice(genie::tile_axis::row, 2);
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::side);
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::wall);
  frame(ImVec2(-1.0f, -1.0f));
  v = scene_view_3d(item_min_, genie::view_pitch::side);
  const genie::vec2 base{2.5f * kCell, 3.0f * kCell};
  screen = v.to_screen_raised(base, {base.x, base.y - 1.5f * kCell});
  click();
  EXPECT_EQ(map().get_tile({2, 2}, std::nullopt, {genie::tile_face::south, 1}), 1);
}

TEST_F(TileToolTest, SideViewMoveGizmoChangesElevationNotDepth) {
  write_tileset();
  build_scene();
  auto sc = ctx_->scene_manager->find("TileScene"_key);
  (*sc)["cell_size"_key] = kCell;
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::side);
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  ctx_->editor_manager->select(genie::object_ref{"TileScene"_key, a_id_});
  frame(ImVec2(-1.0f, -1.0f));
  auto pose = [&] {
    auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"TileScene"_key, a_id_});
    return dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  };
  // "A" stands at x = -50 on the floor: left of the centre, mid screen.
  const ImVec2 pivot(item_min_.x + 50.0f, item_min_.y + 100.0f);
  const ImVec2 to(pivot.x + 30.0f, pivot.y - 20.0f);
  frame(pivot);
  frame(pivot, true);
  frame(to, true);
  frame(to);
  EXPECT_FLOAT_EQ(pose()->position().x, -20.0f);
  EXPECT_FLOAT_EQ(pose()->position().y, -50.0f);
  EXPECT_FLOAT_EQ(pose()->z(), 2.0f * kCell);
  ctx_->editor_manager->undo(*ctx_);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_FLOAT_EQ(pose()->position().x, -50.0f);
  EXPECT_FLOAT_EQ(pose()->z(), 0.0f);
}

TEST_F(TileToolTest, SideViewCanHideTheDepthRowsInFront) {
  write_tileset();
  build_scene();
  map().resolved_tileset(*ctx_->asset_manager);
  map().resolved_atlas(*ctx_->asset_manager);
  map().set_tiles({{1, 0}}, {1}, std::nullopt, {genie::tile_face::south, 0});
  map().set_tiles({{1, 3}}, {1}, std::nullopt, {genie::tile_face::south, 0});
  const auto chunks = map().chunk_coords(std::nullopt, {genie::tile_face::south, 0});
  genie::face_view faces;
  EXPECT_EQ(genie::visible_walls(map(), chunks, 0.0, faces).size(), 2u);
  faces.near_row = kCell; // the far side of depth row 0
  const auto seen = genie::visible_walls(map(), chunks, 0.0, faces);
  ASSERT_EQ(seen.size(), 1u);
  EXPECT_EQ(seen.front().cell.y, 0);
}

// ── Ramp direction, slices below 0, several views ───────────────────────────

namespace {

/// The flat top view of the fixture looking @p heading.
genie::view_2d top_view(ImVec2 item_min, genie::view_heading heading) {
  return {{0.0f, 0.0f}, 1.0f, {200.0f, 200.0f}, {item_min.x, item_min.y}, 0.0f, 1.0f, heading};
}

constexpr genie::tile_face kRamps[] = {genie::tile_face::ramp_north, genie::tile_face::ramp_east,
    genie::tile_face::ramp_south, genie::tile_face::ramp_west};

} // namespace

TEST_F(TileToolTest, ARampRisesTheWayTheViewLooks) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_tile_surface(genie::tile_surface::ramp);
  use(genie::tile_tool::brush, kTile1);
  for (int i = 0; i < 4; ++i) {
    const auto heading = static_cast<genie::view_heading>(i);
    em.set_view_direction(heading);
    frame(ImVec2(-1.0f, -1.0f));
    const genie::vec2 p = top_view(item_min_, heading).to_screen({(static_cast<float>(i) + 0.5f) * kCell, 2.5f * kCell});
    frame(ImVec2(p.x, p.y));
    frame(ImVec2(p.x, p.y), true);
    frame(ImVec2(p.x, p.y));
    EXPECT_EQ(map().ramp_at({i, 2}, 0), kRamps[i]) << i;
  }
}

TEST_F(TileToolTest, ClickingARampAgainTurnsItClockwise) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_tile_surface(genie::tile_surface::ramp);
  use(genie::tile_tool::brush, kTile1);
  for (int i = 0; i < 5; ++i) {
    stroke({{2, 1}});
    EXPECT_EQ(map().ramp_at({2, 1}, 0), kRamps[i % 4]) << i;
    frame(cell_screen({2, 1})); // hovering turns nothing
    EXPECT_EQ(map().ramp_at({2, 1}, 0), kRamps[i % 4]) << i;
  }
  em.undo(*ctx_); // one step per click
  EXPECT_EQ(map().ramp_at({2, 1}, 0), genie::tile_face::ramp_west);

  // A stroke keeps the direction it began with.
  stroke({{2, 1}, {4, 1}});
  EXPECT_EQ(map().ramp_at({2, 1}, 0), genie::tile_face::ramp_north);
  EXPECT_EQ(map().ramp_at({4, 1}, 0), genie::tile_face::ramp_north);

  // Another tile replaces the ramp and rises the way the view looks.
  stroke({{4, 1}});
  use(genie::tile_tool::brush, {genie::tile_brush::kind_t::tile, 2, -1});
  stroke({{4, 1}});
  EXPECT_EQ(map().ramp_at({4, 1}, 0), genie::tile_face::ramp_north);
}

TEST_F(TileToolTest, ASideViewTurnsTheRampThatIsThere) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_view_pitch(genie::view_pitch::side);
  em.set_view_direction(genie::view_heading::east);
  em.set_tile_slice(genie::tile_axis::row, 9); // not this view's
  em.set_tile_slice(genie::tile_axis::column, -2);
  em.set_tile_surface(genie::tile_surface::ramp);
  use(genie::tile_tool::brush, kTile1);
  frame(ImVec2(-1.0f, -1.0f));
  // Looking east, south is to the right: row 1, level 0.
  const ImVec2 at(item_min_.x + 100.0f + 1.5f * kCell, item_min_.y + 100.0f - 0.5f * kCell);
  auto click = [&] {
    frame(at);
    frame(at, true);
    frame(at);
  };
  click();
  EXPECT_EQ(map().ramp_at({-2, 1}, 0), genie::tile_face::ramp_east);
  click();
  EXPECT_EQ(map().ramp_at({-2, 1}, 0), genie::tile_face::ramp_south);
  use(genie::tile_tool::erase, kTile1);
  click();
  EXPECT_FALSE(genie::is_ramp(map().ramp_at({-2, 1}, 0)));
}

TEST_F(TileToolTest, PaintsUndergroundFloors) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_tile_level(-1);
  use(genie::tile_tool::brush, kTile1);
  stroke({{2, 1}}); // drawn one cell down the screen: row 0
  EXPECT_EQ(map().get_tile({2, 0}, std::nullopt, {genie::tile_face::floor, -1}), 1);
  EXPECT_EQ(painted(), 0) << "nothing on level 0";
}

TEST_F(TileToolTest, PageKeysMoveTheSliceOfTheHoveredView) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  auto press = [&](ImGuiKey key) {
    ImGui::GetIO().AddKeyEvent(key, true);
    frame(cell_screen({0, 0}));
    ImGui::GetIO().AddKeyEvent(key, false);
    frame(cell_screen({0, 0}));
  };
  frame(cell_screen({0, 0}));
  press(ImGuiKey_PageDown);
  EXPECT_EQ(em.tile_level(), -1);
  em.set_view_pitch(genie::view_pitch::side);
  press(ImGuiKey_PageUp);
  EXPECT_EQ(em.tile_slice(genie::tile_axis::row), 1);
  em.set_view_direction(genie::view_heading::west);
  press(ImGuiKey_PageDown);
  EXPECT_EQ(em.tile_slice(genie::tile_axis::column), -1);
  EXPECT_EQ(em.tile_level(), -1);
  press(ImGuiKey_H);
  EXPECT_TRUE(em.slice_range_of(genie::tile_axis::column).on);
  EXPECT_FALSE(em.slice_range_of(genie::tile_axis::level).on);
}

TEST_F(TileToolTest, EachViewportHasItsOwnViewTargetsAndTool) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_tile_surface(genie::tile_surface::wall);
  em.set_tile_slice(genie::tile_axis::row, 3);
  use(genie::tile_tool::brush, kTile1);
  (*vp_)["view"_key] = int32_t{1}; // the front view, while view 0 is active
  ASSERT_EQ(em.active_view(), 0);
  renderer_.pass_descs.clear();
  // Column 2, level 1.
  const ImVec2 at(item_min_.x + 100.0f + 2.5f * kCell, item_min_.y + 100.0f - 1.5f * kCell);
  frame(at);
  EXPECT_EQ(em.active_view(), 0) << "hovering is not enough";
  ASSERT_FALSE(renderer_.pass_descs.empty());
  EXPECT_NE(renderer_.pass_descs.front().slot, 0) << "targets of its own";
  frame(at, true);
  EXPECT_EQ(em.active_view(), 1);
  frame(at);
  EXPECT_EQ(map().get_tile({2, 3}, std::nullopt, {genie::tile_face::south, 1}), 1);
}

TEST_F(TileToolTest, SlicingFadesOrHidesTheTilesOutsideTheSlice) {
  write_tileset();
  build_scene();
  map().set_tiles({{0, 0}}, {1});
  map().set_tiles({{3, 0}}, {1}, std::nullopt, {genie::tile_face::floor, -1});
  // The alpha of the floor drawn at screen column @p x.
  auto alpha_at = [&](int x) {
    renderer_.draws.clear();
    frame(ImVec2(-1.0f, -1.0f));
    const float left = static_cast<float>(x) * kCell / 100.0f;
    for (const auto& draw : renderer_.draws) {
      if (draw.vertex_bytes.size() != sizeof(test::captured_geometry_vertex) * static_cast<size_t>(draw.vertex_count))
        continue;
      const auto* v = reinterpret_cast<const test::captured_geometry_vertex*>(draw.vertex_bytes.data());
      for (int i = 0; i < draw.vertex_count; ++i)
        if (std::abs(v[i].x - left) < 1e-4f)
          return v[i].a;
    }
    return -1.0f;
  };
  auto& em = *ctx_->editor_manager;
  EXPECT_FLOAT_EQ(alpha_at(0), 1.0f);
  EXPECT_FLOAT_EQ(alpha_at(3), 1.0f);
  em.set_slice_range(genie::tile_axis::level, {true});
  EXPECT_FLOAT_EQ(alpha_at(0), 1.0f);
  EXPECT_LT(alpha_at(3), 0.5f);
  em.set_tile_level(-1);
  EXPECT_LT(alpha_at(0), 0.5f);
  EXPECT_FLOAT_EQ(alpha_at(3), 1.0f);
  // One more level above the selected one is shown.
  em.set_slice_range(genie::tile_axis::level, {true, 0, 1});
  EXPECT_FLOAT_EQ(alpha_at(0), 1.0f);
  EXPECT_FLOAT_EQ(alpha_at(3), 1.0f);
  // Hiding drops what is outside; `alpha_at()` finds nothing there.
  em.set_slice_range(genie::tile_axis::level, {true});
  em.set_slice_mode(genie::slice_mode::hide);
  EXPECT_FLOAT_EQ(alpha_at(0), -1.0f);
  EXPECT_FLOAT_EQ(alpha_at(3), 1.0f);
}

TEST_F(TileToolTest, HiddenObjectsAreNotPicked) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  const genie::object_ref a{"TileScene"_key, a_id_};
  auto click_a = [&] {
    const ImVec2 at(item_min_.x + 50.0f, item_min_.y + 50.0f);
    frame(at);
    frame(at, true);
    frame(at);
  };
  em.set_tile_slice(genie::tile_axis::level, 2);
  em.set_slice_range(genie::tile_axis::level, {true});
  em.set_slice_mode(genie::slice_mode::hide);
  click_a();
  EXPECT_NE(em.current_selection(), a) << "A stands on level 0";
  em.set_slice_range(genie::tile_axis::level, {true, 2, 0});
  click_a();
  EXPECT_EQ(em.current_selection(), a);
}

// ── Grid gizmo (spec/21_editor_ux 4.2) ──────────────────────────────────────

namespace {

/// The gizmo's places in a 400 x 400 view from above, facing north, from the
/// view's top-left: +x is right, +y down the screen and +z up.
constexpr ImVec2 kGizmoOrigin{25.0f, 284.0f};
constexpr ImVec2 kLevelKnob{25.0f, 240.0f};
constexpr ImVec2 kLevelToggle{25.0f, 184.0f};
constexpr ImVec2 kLevelAbove{25.0f, 223.0f};
constexpr ImVec2 kLevelBelow{25.0f, 257.0f};
constexpr ImVec2 kRowKnob{25.0f, 328.0f};
constexpr ImVec2 kColumnKnob{69.0f, 284.0f};

} // namespace

TEST_F(TileToolTest, GridGizmoPicksAndSlicesTheFloor) {
  write_tileset();
  build_scene();
  enlarge_view();
  auto& em = *ctx_->editor_manager;
  auto at = [&](ImVec2 p, float dx = 0.0f, float dy = 0.0f) {
    return ImVec2(item_min_.x + p.x + dx, item_min_.y + p.y + dy);
  };
  auto drag = [&](ImVec2 from, float dx, float dy) {
    frame(at(from));
    frame(at(from), true);
    frame(at(from, dx, dy), true);
    frame(at(from, dx, dy));
  };
  // Without the grid, a tile tool or slicing there is no gizmo.
  em.set_show_grid(false);
  drag(kLevelKnob, 0.0f, -27.0f);
  EXPECT_EQ(em.tile_level(), 0);

  em.set_show_grid(true);
  drag(kLevelKnob, 0.0f, -27.0f);
  EXPECT_EQ(em.tile_level(), 3);
  drag(kColumnKnob, -18.0f, 0.0f);
  EXPECT_EQ(em.tile_slice(genie::tile_axis::column), -2);
  drag(kRowKnob, 0.0f, 18.0f);
  EXPECT_EQ(em.tile_slice(genie::tile_axis::row), 2);

  drag(kLevelToggle, 0.0f, 0.0f);
  EXPECT_TRUE(em.slice_range_of(genie::tile_axis::level).on);
  drag(kLevelAbove, 0.0f, -18.0f);
  drag(kLevelBelow, 0.0f, 9.0f);
  EXPECT_EQ(em.slice_range_of(genie::tile_axis::level).above, 2);
  EXPECT_EQ(em.slice_range_of(genie::tile_axis::level).below, 1);
  EXPECT_EQ(em.tile_level(), 3) << "the handles leave the selected floor";

  EXPECT_EQ(em.current_slice_mode(), genie::slice_mode::fade);
  drag(kGizmoOrigin, 0.0f, 0.0f);
  EXPECT_EQ(em.current_slice_mode(), genie::slice_mode::hide);

  // Slicing keeps the gizmo, so that it can be switched off again.
  em.set_show_grid(false);
  drag(kLevelToggle, 0.0f, 0.0f);
  EXPECT_FALSE(em.slicing());
}

TEST_F(TileToolTest, GridGizmoArmsFollowTheViewsAxes) {
  write_tileset();
  build_scene();
  enlarge_view();
  auto& em = *ctx_->editor_manager;
  em.set_show_grid(true);
  auto drag = [&](float x, float y, float dx, float dy) {
    frame(ImVec2(-1.0f, -1.0f)); // lays the view out
    const ImVec2 from(item_min_.x + x, item_min_.y + y);
    const ImVec2 to(from.x + dx, from.y + dy);
    frame(from);
    frame(from, true);
    frame(to, true);
    frame(to);
  };
  // Isometric: +x goes down to the right, by the 2:1 foreshortening.
  em.set_view_pitch(genie::view_pitch::isometric);
  drag(144.7f, 359.0f, 16.1f, 8.05f);
  EXPECT_EQ(em.tile_slice(genie::tile_axis::column), 2);
  // From the side looking south, +x is to the left.
  em.set_view_pitch(genie::view_pitch::side);
  em.set_view_direction(genie::view_heading::south);
  drag(72.0f, 380.0f, -18.0f, 0.0f);
  EXPECT_EQ(em.tile_slice(genie::tile_axis::column), 4);
}

TEST_F(TileToolTest, GridGizmoKeepsThePointerFromTheTileTool) {
  write_tileset();
  build_scene();
  enlarge_view();
  use(genie::tile_tool::brush, kTile1);
  frame(ImVec2(-1.0f, -1.0f)); // lays the view out
  const ImVec2 knob(item_min_.x + kLevelKnob.x, item_min_.y + kLevelKnob.y);
  frame(knob);
  frame(knob, true);
  frame(knob);
  EXPECT_EQ(painted(), 0);
}

// ── What the views show of each other (spec/21_editor_ux 4.1) ───────────────

namespace {

constexpr ImU32 kCursorRgb = 0x3CDCFF; // yellow
constexpr ImU32 kLevelRgb = 0xFF965A;  // blue
constexpr ImU32 kRowRgb = 0x64DC6E;    // green
constexpr ImU32 kColumnRgb = 0x5A64FF; // red

} // namespace

TEST_F(TileToolTest, ViewsShowTheCursorOfTheHoveredOne) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_tile_slice(genie::tile_axis::row, 3);
  use(genie::tile_tool::brush, kTile1);
  auto show = [&](int32_t view, ImVec2 mouse) {
    (*vp_)["view"_key] = view;
    frame(mouse);
  };
  const ImVec2 away(-1.0f, -1.0f);
  // Top view: cell (2, 1) on level 0.
  show(0, away); // ImGui has sized the window from here on
  show(0, cell_screen({2, 1}));
  show(1, away); // front: column 2, level 0
  auto box = drawn_in(kCursorRgb);
  ASSERT_TRUE(box);
  EXPECT_NEAR(box->min.x, 20.0f, 4.5f);
  EXPECT_NEAR(box->max.x, 30.0f, 4.5f);
  EXPECT_NEAR(box->min.y, -10.0f, 4.5f);
  EXPECT_NEAR(box->max.y, 0.0f, 4.5f);
  // The pointer left every view.
  show(1, away);
  show(1, away);
  EXPECT_FALSE(drawn_in(kCursorRgb));

  // Front view: column -4, level 2 of row 3; the side view looking east shows
  // rows from left to right.
  show(1, ImVec2(item_min_.x + 100.0f - 3.5f * kCell, item_min_.y + 100.0f - 2.5f * kCell));
  EXPECT_EQ(em.current_tile_guides().cell, (tile_coord{-4, 3}));
  EXPECT_EQ(em.current_tile_guides().level, 2);
  show(2, away);
  box = drawn_in(kCursorRgb);
  ASSERT_TRUE(box);
  EXPECT_NEAR(box->min.x, 30.0f, 4.5f);
  EXPECT_NEAR(box->max.x, 40.0f, 4.5f);
  EXPECT_NEAR(box->min.y, -30.0f, 4.5f);
  EXPECT_NEAR(box->max.y, -20.0f, 4.5f);
}

TEST_F(TileToolTest, ViewsShowTheSlicesTheOthersPaintOn) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_tile_slice(genie::tile_axis::level, 2);
  em.set_tile_slice(genie::tile_axis::row, -3);
  em.set_tile_slice(genie::tile_axis::column, 4);
  use(genie::tile_tool::brush, kTile1);
  const ImVec2 away(-1.0f, -1.0f);
  auto show = [&](int32_t view) {
    (*vp_)["view"_key] = view;
    frame(away);
  };
  // A single view has nothing to show.
  show(0);
  for (const ImU32 rgb : {kLevelRgb, kRowRgb, kColumnRgb})
    EXPECT_FALSE(drawn_in(rgb));

  show(1); // the front view: the top view's level 2
  auto strip = drawn_in(kLevelRgb);
  ASSERT_TRUE(strip);
  EXPECT_NEAR(strip->min.y, -30.0f, 3.0f);
  EXPECT_NEAR(strip->max.y, -20.0f, 3.0f);
  EXPECT_FALSE(drawn_in(kRowRgb)) << "its own slice";
  EXPECT_FALSE(drawn_in(kColumnRgb)) << "no view paints on it";

  show(0); // the top view: row -3, on level 2's plane
  strip = drawn_in(kRowRgb);
  ASSERT_TRUE(strip);
  EXPECT_NEAR(strip->min.y, -50.0f, 3.0f);
  EXPECT_NEAR(strip->max.y, -40.0f, 3.0f);
  EXPECT_FALSE(drawn_in(kLevelRgb));

  show(2);
  show(1); // looking north, column 4 runs up the screen
  strip = drawn_in(kColumnRgb);
  ASSERT_TRUE(strip);
  EXPECT_NEAR(strip->min.x, 40.0f, 3.0f);
  EXPECT_NEAR(strip->max.x, 50.0f, 3.0f);

  // They go with the tile grid, and with the tool.
  em.set_show_tile_grid(false);
  show(2);
  show(1);
  EXPECT_FALSE(drawn_in(kColumnRgb));
  em.set_show_tile_grid(true);
  em.set_tile_tool(genie::tile_tool::none);
  show(2);
  show(1);
  EXPECT_FALSE(drawn_in(kColumnRgb));
}

TEST_F(TileToolTest, EveryViewShowsTheGhostOfTheHoveredOne) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_show_tile_grid(false); // no guides, only ghosts
  em.set_tile_brush_size(3);
  use(genie::tile_tool::brush, kTile1);
  const ImVec2 away(-1.0f, -1.0f);
  auto show = [&](int32_t view, ImVec2 mouse) {
    (*vp_)["view"_key] = view;
    frame(mouse);
  };
  auto expect_box = [&](float x0, float y0, float x1, float y1) {
    const auto box = drawn_in(kCursorRgb);
    ASSERT_TRUE(box);
    EXPECT_NEAR(box->min.x, x0, 4.0f);
    EXPECT_NEAR(box->min.y, y0, 4.0f);
    EXPECT_NEAR(box->max.x, x1, 4.0f);
    EXPECT_NEAR(box->max.y, y1, 4.0f);
  };
  /// How many corners of see-through tile images the last frame drew.
  auto images = [&] {
    return std::count_if(vertices_.begin(), vertices_.end(),
        [](const ImDrawVert& v) { return v.col == IM_COL32(255, 255, 255, 160); });
  };
  show(0, away); // ImGui has sized the window from here on

  // The ground floor, painted in the top view: 3 x 3 cells around (2, 1).
  show(0, cell_screen({2, 1}));
  EXPECT_EQ(images(), 9 * 4);
  em.set_view_pitch(genie::view_pitch::top, 1);
  show(1, away);
  EXPECT_EQ(images(), 9 * 4);
  expect_box(10.0f, 0.0f, 40.0f, 30.0f);
  // From the side the floor is a line.
  em.set_view_pitch(genie::view_pitch::side, 1);
  show(0, cell_screen({2, 1}));
  show(1, away);
  expect_box(10.0f, 0.0f, 40.0f, 0.0f);

  // Walls of level 2 on row 0, painted from the front.
  em.set_tile_brush_size(1);
  em.set_tile_surface(genie::tile_surface::wall);
  const ImVec2 wall(item_min_.x + 100.0f + 2.5f * kCell, item_min_.y + 100.0f - 2.5f * kCell);
  show(1, wall);
  show(0, away);
  EXPECT_EQ(images(), 4);
  // Edge on when looking east: a line as tall as the wall.
  show(1, wall);
  show(2, away);
  expect_box(10.0f, -30.0f, 10.0f, -20.0f);

  // A rectangle in progress shows everywhere too.
  em.set_tile_surface(genie::tile_surface::floor);
  use(genie::tile_tool::rect, kTile1);
  em.set_view_pitch(genie::view_pitch::top, 1);
  show(0, cell_screen({0, 0}));
  auto other = dynamic::instantiate<wish::ui_element>("wish"_key, "Viewport"_key);
  for (const auto key : {"width"_key, "height"_key})
    (*other)[key] = int32_t{200};
  (*other)["camera_zoom"_key] = 1.0f;
  (*other)["scene"_key] = std::string{"TileScene"};
  (*other)["view"_key] = int32_t{1};
  show(0, cell_screen({0, 0}));
  const ImVec2 last = cell_screen({3, 1});
  (*vp_)["view"_key] = int32_t{0};
  frame(cell_screen({0, 0}), true);
  frame(last, true);
  std::swap(vp_, other);
  frame(away, true);
  EXPECT_EQ(images(), 8 * 4);
  expect_box(0.0f, 0.0f, 40.0f, 20.0f);
  std::swap(vp_, other);
  frame(last);

  // The pointer left every view.
  em.set_tile_tool(genie::tile_tool::brush);
  for (int i = 0; i < 2; ++i)
    show(1, away);
  EXPECT_EQ(images(), 0);
  EXPECT_FALSE(drawn_in(kCursorRgb));
}

TEST_F(TileToolTest, TileEdgesAreDrawnWithTheirTiles) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  const ImVec2 away(-1.0f, -1.0f);
  // The quads of the frame, and which of them are lines (unlit).
  std::vector<test::captured_quad> quads;
  auto draw = [&] {
    renderer_.draws.clear();
    renderer_.pass_descs.clear();
    frame(away);
    quads = test::geometry_quads(renderer_, 200.0f, 200.0f);
    return std::count_if(quads.begin(), quads.end(), [](const auto& q) { return q.v0.emissive == 1.0f; });
  };
  auto is_line = [&](size_t i) { return quads[i].v0.emissive == 1.0f; };
  const genie::face_ref south{genie::tile_face::south, 0}, north{genie::tile_face::north, 0};

  // Two floor tiles: four lines each, inside the tiles.
  map().set_tiles({{0, 0}, {1, 0}}, {1, 1});
  EXPECT_EQ(draw(), 0);
  em.set_show_tile_edges(true);
  EXPECT_EQ(draw(), 8);
  for (size_t i = 0; i < quads.size(); ++i)
    if (is_line(i))
      for (const ImVec2& p : {quads[i].p1, quads[i].p2, quads[i].p3, quads[i].p4}) {
        EXPECT_GE(p.x, 100.0f - 1e-3f);
        EXPECT_LE(p.x, 120.0f + 1e-3f);
        EXPECT_GE(p.y, 100.0f - 1e-3f);
        EXPECT_LE(p.y, 110.0f + 1e-3f);
      }
  map().set_tiles({{0, 0}, {1, 0}}, {0, 0});
  // Over a building's picture, the sides of its box that are seen: its front
  // and its roof.
  const genie::face_ref building{genie::tile_face::building_south, 0};
  map().set_tiles({{0, 0}}, {31}, std::nullopt, building);
  EXPECT_EQ(draw(), 8);
  EXPECT_FALSE(is_line(0)) << "over the picture";
  map().set_tiles({{0, 0}}, {0}, std::nullopt, building);

  // From the front, a wall in front of another is drawn over its lines; the
  // face turned away has none.
  em.set_view_pitch(genie::view_pitch::side);
  map().set_tiles({{0, 0}}, {1}, std::nullopt, south);
  map().set_tiles({{0, 0}}, {1}, std::nullopt, north);
  map().set_tiles({{0, 3}}, {1}, std::nullopt, south);
  EXPECT_EQ(draw(), 8);
  std::string order;
  for (size_t i = 0; i < quads.size(); ++i)
    order += is_line(i) ? 'l' : 't';
  EXPECT_EQ(order, "tlllltllll");

  // Only the selected map's.
  em.clear_selection();
  EXPECT_EQ(draw(), 0);
}

// ── Blocks mode (spec/71_block_shapes/DESIGN.md section 7) ───────────────────

namespace {

genie::block_brush blocks_of(const char* shape, uint8_t color = 3) {
  genie::block_brush brush;
  brush.block.shape = *genie::parse_block_shape(shape);
  brush.block.color = color;
  return brush;
}

} // namespace

TEST_F(TileToolTest, BlocksPlaceStackAndUndoAsOneStrokeEach) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_blocks_mode(true);
  em.set_tile_tool(genie::tile_tool::brush);
  em.set_block_brush(blocks_of("cube"));
  stroke({{0, 0}, {1, 0}, {2, 0}});
  for (int32_t x = 0; x < 3; ++x) {
    EXPECT_EQ(map().block_at({x, 0}, 0).shape, *genie::parse_block_shape("cube")) << x;
    EXPECT_EQ(map().block_at({x, 0}, 0).color, 3);
    EXPECT_TRUE(map().block_at({x, 0}, 1).thin()) << "a stroke keeps to its level";
  }
  // From above the top of (0, 0) shows one cell up the screen: on it goes the
  // next; its south side, over the cell itself, takes one in front.
  stroke({{0, -1}});
  EXPECT_FALSE(map().block_at({0, 0}, 1).thin());
  EXPECT_TRUE(map().block_at({0, -1}, 0).thin());
  stroke({{2, 0}});
  EXPECT_FALSE(map().block_at({2, 1}, 0).thin());
  // Off the surface, the active level counts.
  genie::block_brush flat = blocks_of("slab");
  flat.on_surface = false;
  flat.height = 3;
  em.set_block_brush(flat);
  stroke({{1, 0}});
  for (int32_t level = 0; level < 3; ++level)
    EXPECT_EQ(map().block_at({1, 0}, level).shape, flat.block.shape) << level;

  for (int i = 0; i < 4; ++i)
    ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_TRUE(map().block_levels().empty());
  EXPECT_FALSE(em.can_undo());
  for (int i = 0; i < 4; ++i)
    ASSERT_TRUE(em.redo(*ctx_));
  EXPECT_EQ(map().block_at({1, 0}, 2).shape, flat.block.shape);
  EXPECT_FALSE(map().block_at({2, 1}, 0).thin());
}

TEST_F(TileToolTest, ReshapingKeepsTilesAndErasingTakesThem) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  const genie::face_ref south{genie::tile_face::south, 0}, top{genie::tile_face::floor, 1};
  map().set_tiles({{0, 0}}, {1}, std::nullopt, south);
  map().set_tiles({{0, 0}}, {2}, std::nullopt, top);
  em.set_blocks_mode(true);
  genie::block_brush brush = blocks_of("wedge");
  brush.on_surface = false;
  em.set_block_brush(brush);
  em.set_tile_tool(genie::tile_tool::brush);
  stroke({{0, 0}});
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, south), 1);
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, top), 2);
  EXPECT_EQ(map().block_at({0, 0}, 0).turns, 0) << "it rises the way the view looks";
  genie::turn_block_brush(em, 1);
  stroke({{0, 0}});
  EXPECT_EQ(map().block_at({0, 0}, 0).turns, 1);
  em.set_tile_tool(genie::tile_tool::erase);
  stroke({{0, 0}});
  EXPECT_FALSE(genie::has_block(map(), {0, 0}, 0));
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, south), 0);
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, top), 0);
  ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_EQ(map().block_at({0, 0}, 0).turns, 1);
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, top), 2);
}

TEST_F(TileToolTest, RampsBecomeBlocksAndBackWithUndo) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  const genie::face_ref east{genie::tile_face::ramp_east, 0}, south{genie::tile_face::ramp_south, 0};
  map().set_tiles({{0, 0}}, {1}, std::nullopt, east);
  em.set_blocks_mode(true);
  genie::block_brush brush = blocks_of("ramp");
  brush.on_surface = false;
  em.set_block_brush(brush);
  em.set_tile_tool(genie::tile_tool::brush);
  stroke({{0, 0}}); // the same shape: a quarter turn clockwise
  EXPECT_EQ(map().ramp_at({0, 0}, 0), genie::tile_face::ramp_south);
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, south), 1) << "its tile turned with it";
  brush.block.shape = *genie::parse_block_shape("cube");
  em.set_block_brush(brush);
  stroke({{0, 0}});
  EXPECT_EQ(map().ramp_at({0, 0}, 0), genie::tile_face::floor);
  ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_EQ(map().block_at({0, 0}, 0).shape, genie::ramp_shape_id());
  EXPECT_EQ(map().block_at({0, 0}, 0).color, 3);
  ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_EQ(map().ramp_at({0, 0}, 0), genie::tile_face::ramp_east);
  EXPECT_TRUE(map().block_levels().empty());
  ASSERT_TRUE(em.redo(*ctx_));
  EXPECT_EQ(map().block_at({0, 0}, 0).shape, genie::ramp_shape_id());
}

TEST_F(TileToolTest, PaintingTheSameShapeAgainTurnsItClockwise) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_blocks_mode(true);
  em.set_tile_tool(genie::tile_tool::brush);
  em.set_block_brush(blocks_of("wedge")); // on the surface: the block under the pointer
  for (const int turns : {0, 1, 2, 3, 0}) {
    stroke({{0, 0}});
    EXPECT_EQ(map().block_at({0, 0}, 0).turns, turns);
  }
  EXPECT_EQ(map().block_levels(), std::vector<int32_t>{0}) << "nothing was stacked on it";
  ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_EQ(map().block_at({0, 0}, 0).turns, 3) << "one undo step per click";

  // Dragging on from a turned block lays the others the same way.
  stroke({{0, 0}});
  stroke({{0, 0}, {1, 0}, {2, 0}});
  for (int32_t x = 0; x < 3; ++x)
    EXPECT_EQ(map().block_at({x, 0}, 0).turns, 1) << x;

  // A tall brush turns its whole column.
  genie::block_brush tall = blocks_of("stairs");
  tall.on_surface = false;
  tall.height = 3;
  em.set_block_brush(tall);
  stroke({{0, 2}});
  stroke({{0, 2}});
  for (int32_t level = 0; level < 3; ++level)
    EXPECT_EQ(map().block_at({0, 2}, level).turns, 1) << level;
  EXPECT_TRUE(map().block_at({0, 2}, 3).thin());

  // With Shift the brush places as it stands; another shape replaces.
  stroke({{0, 2}}, /*alt=*/false, /*shift=*/true);
  EXPECT_EQ(map().block_at({0, 2}, 0).turns, 0);
  genie::block_brush other = blocks_of("wedge");
  other.on_surface = false;
  em.set_block_brush(other);
  stroke({{0, 2}});
  EXPECT_EQ(map().block_at({0, 2}, 0).shape, other.block.shape);
  EXPECT_EQ(map().block_at({0, 2}, 0).turns, 0);
}

TEST_F(TileToolTest, TheThinWallBrushAddsSides) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_blocks_mode(true);
  em.set_tile_tool(genie::tile_tool::brush);
  genie::block_brush brush = blocks_of("thin_wall");
  brush.on_surface = false;
  em.set_block_brush(brush);
  stroke({{0, 0}});
  EXPECT_EQ(map().thin_wall_sides({0, 0}, 0), genie::block_side_bit(genie::tile_face::south));
  em.set_view_direction(genie::view_heading::east);
  const ImVec2 at(item_min_.x + 105.0f, item_min_.y + 95.0f); // (0, 0) looking east
  frame(at);
  frame(at, true);
  frame(at);
  EXPECT_EQ(map().thin_wall_sides({0, 0}, 0),
      genie::block_side_bit(genie::tile_face::south) | genie::block_side_bit(genie::tile_face::west));
}

TEST_F(TileToolTest, RecolorPickFillAndRectangleOfBlocks) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_blocks_mode(true);
  genie::block_brush brush = blocks_of("slab", 2);
  brush.on_surface = false;
  brush.block.flipped = true;
  em.set_block_brush(brush);
  em.set_tile_tool(genie::tile_tool::rect);
  stroke({{-2, -2}, {1, 1}});
  EXPECT_EQ(map().block_at({-2, 1}, 0).color, 2);
  EXPECT_EQ(map().block_at({1, -2}, 0).color, 2);
  EXPECT_TRUE(map().block_at({2, 1}, 0).thin());
  ASSERT_TRUE(em.undo(*ctx_)) << "one step";
  EXPECT_TRUE(map().block_levels().empty());
  ASSERT_TRUE(em.redo(*ctx_));

  brush.block = {*genie::parse_block_shape("cube"), 0, false, {}, 7};
  brush.recolor = true;
  em.set_block_brush(brush);
  em.set_tile_tool(genie::tile_tool::brush);
  stroke({{0, 0}, {4, 0}});
  EXPECT_EQ(map().block_at({0, 0}, 0).color, 7);
  EXPECT_EQ(map().block_at({0, 0}, 0).shape, *genie::parse_block_shape("slab"));
  EXPECT_TRUE(map().block_at({3, 0}, 0).thin()) << "nothing there to color";

  em.set_tile_tool(genie::tile_tool::pick);
  stroke({{-1, 0}});
  EXPECT_EQ(em.current_block_brush().block.color, 2);
  EXPECT_TRUE(em.current_block_brush().block.flipped);

  brush.recolor = false;
  em.set_block_brush(brush);
  em.set_tile_tool(genie::tile_tool::fill);
  stroke({{-1, 0}});
  EXPECT_EQ(map().block_at({-2, -2}, 0).shape, *genie::parse_block_shape("cube"));
  EXPECT_EQ(map().block_at({0, 0}, 0).shape, *genie::parse_block_shape("slab")) << "another color";
}

TEST_F(TileToolTest, BlocksModeDrawsSolidColorsWithoutATileset) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  map().set_tiles({{0, 0}}, {1});
  map().set_tiles({{0, 0}}, {1}, std::nullopt, {genie::tile_face::south, 0});
  const auto quads = [&] {
    renderer_.draws.clear();
    renderer_.pass_descs.clear();
    frame(ImVec2(-1.0f, -1.0f));
    return test::geometry_quads(renderer_, 200.0f, 200.0f);
  };
  EXPECT_EQ(quads().size(), 2u);
  em.set_blocks_mode(true);
  const auto solid = quads();
  ASSERT_GE(solid.size(), 2u);
  for (const auto& q : solid)
    EXPECT_EQ(q.v0.emissive, 1.0f) << "no lights";
  em.set_show_block_tiles(true);
  EXPECT_EQ(quads().size(), 2u);

  // Without a tileset there is nothing to paint, but all to build.
  map().set_tileset("");
  em.set_show_block_tiles(false);
  em.set_tile_tool(genie::tile_tool::brush);
  em.set_block_brush(blocks_of("cone"));
  stroke({{3, 3}});
  EXPECT_FALSE(map().block_at({3, 3}, 0).thin());
  EXPECT_GT(quads().size(), 2u);
}

TEST_F(TileToolTest, TilesArePaintedOnTheSlotUnderThePointer) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  map().set_blocks({{0, 0}, {1, 0}, {2, 0}}, 0, {*genie::parse_block_shape("cube"), 0, false, {}, 1});
  use(genie::tile_tool::brush, kTile1);
  stroke({{0, 0}, {1, 0}});
  const genie::face_ref south{genie::tile_face::south, 0}, top{genie::tile_face::floor, 1};
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, south), 1);
  EXPECT_EQ(map().get_tile({1, 0}, std::nullopt, south), 1);
  EXPECT_EQ(map().get_tile({2, 0}, std::nullopt, south), 0);
  EXPECT_EQ(painted(), 0) << "not the ground behind the block";
  ASSERT_TRUE(em.current_block_slot_hover());
  EXPECT_EQ(em.current_block_slot_hover()->side, genie::tile_face::south);
  stroke({{2, -1}}); // its top shows a cell up the screen
  EXPECT_EQ(map().get_tile({2, 0}, std::nullopt, top), 1);
  EXPECT_EQ(map().block_at({2, 0}, 0).color, 1) << "the shape stays";

  use(genie::tile_tool::brush, {genie::tile_brush::kind_t::tile, 2, -1});
  em.set_tile_tool(genie::tile_tool::fill);
  stroke({{0, 0}});
  EXPECT_EQ(map().get_tile({1, 0}, std::nullopt, south), 2);
  EXPECT_EQ(map().get_tile({2, 0}, std::nullopt, south), 0);
  em.set_tile_tool(genie::tile_tool::erase);
  stroke({{0, 0}});
  EXPECT_EQ(map().get_tile({0, 0}, std::nullopt, south), 0);
  for (int i = 0; i < 4; ++i)
    ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_EQ(map().get_tile({1, 0}, std::nullopt, south), 0);
  EXPECT_FALSE(em.can_undo());

  // Beside the blocks the chosen surface counts, as always.
  use(genie::tile_tool::brush, kTile1);
  stroke({{5, 5}});
  EXPECT_EQ(map().get_tile({5, 5}), 1);
}

TEST_F(TileToolTest, TheBlockPaletteIsOneItemAndChoosesShapesAndColors) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_blocks_mode(true);
  em.set_block_brush(blocks_of("cube", 1));
  auto node = std::dynamic_pointer_cast<wish::ui_element>(
      dynamic::instantiate<wish::ui_element>("wish"_key, "BlockPalette"_key));
  ASSERT_TRUE(node);
  (*node)["cell"_key] = int32_t{40};
  ImVec2 from, size;
  const auto draw = [&](ImVec2 mouse, bool left) {
    ImGuiIO& io = ImGui::GetIO();
    io.MousePos = mouse;
    io.MouseDown[ImGuiMouseButton_Left] = left;
    ImGui::NewFrame();
    ImGui::SetNextWindowSize({440.0f, 600.0f});
    ImGui::Begin("P");
    from = ImGui::GetCursorScreenPos();
    genie::render_block_palette(renderer_, *node, *ctx_);
    size = ImGui::GetItemRectSize();
    ImGui::End();
    ImGui::EndFrame();
  };
  draw({-1.0f, -1.0f}, false);
  draw({-1.0f, -1.0f}, false);
  EXPECT_GT(size.y, 3.0f * 40.0f) << "the layout around it measures all its rows";
  const float step = 40.0f + ImGui::GetStyle().ItemSpacing.x;
  const auto click = [&](ImVec2 at) {
    draw(at, false);
    draw(at, true);
    draw(at, false);
  };
  click({from.x + 2.0f * step + 20.0f, from.y + 20.0f}); // thin wall, cube, slab 1/4
  EXPECT_EQ(em.current_block_brush().block.shape, *genie::parse_block_shape("slab_low"));
  EXPECT_EQ(em.current_tile_tool(), genie::tile_tool::brush);
  const float swatch = ImGui::GetFrameHeight() * 1.2f;
  click({from.x + swatch + ImGui::GetStyle().ItemSpacing.x + 5.0f, from.y + size.y - swatch * 0.5f});
  EXPECT_GT(em.current_block_brush().block.color, 1) << "a swatch of the last row";
}

TEST_F(TileToolTest, BlocksArePaintedFromTheSideAndIsometrically) {
  write_tileset();
  build_scene();
  auto& em = *ctx_->editor_manager;
  em.set_blocks_mode(true);
  em.set_tile_tool(genie::tile_tool::brush);
  em.set_block_brush(blocks_of("cube"));
  em.set_view_pitch(genie::view_pitch::side);
  em.set_tile_slice(genie::tile_axis::row, 2);
  stroke({{0, -1}, {0, -3}}); // up the screen: levels
  for (int32_t level = 0; level < 3; ++level)
    EXPECT_FALSE(map().block_at({0, 2}, level).thin()) << level;
  ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_TRUE(map().block_levels().empty());

  em.set_view_pitch(genie::view_pitch::isometric);
  const ImVec2 at(item_min_.x + 100.0f, item_min_.y + 104.0f);
  for (int i = 0; i < 2; ++i) {
    frame(at);
    frame(at, true);
    frame(at);
  }
  // The second one lands on or beside the first, never in it.
  size_t blocks = 0;
  for (const int32_t level : map().block_levels())
    for (int32_t y = -4; y < 4; ++y)
      for (int32_t x = -4; x < 4; ++x)
        blocks += !map().block_at({x, y}, level).thin();
  EXPECT_EQ(blocks, 2u);
}

TEST_F(TileToolTest, GridGizmoArmsMeetAtTheOriginInEveryHeading) {
  write_tileset();
  build_scene();
  enlarge_view();
  auto& em = *ctx_->editor_manager;
  em.set_show_grid(true);
  constexpr float d = 0.70710678f;
  // The arms of the level, row and column, from above. The level's leans aside
  // where +x (looking east) or +y (looking south) runs up the screen too.
  struct {
    genie::view_heading heading;
    genie::vec2 arms[3];
  } const cases[] = {
      {genie::view_heading::north, {{0.0f, -1.0f}, {0.0f, 1.0f}, {1.0f, 0.0f}}},
      {genie::view_heading::east, {{-d, -d}, {1.0f, 0.0f}, {0.0f, -1.0f}}},
      {genie::view_heading::south, {{d, -d}, {0.0f, -1.0f}, {-1.0f, 0.0f}}},
      {genie::view_heading::west, {{0.0f, -1.0f}, {-1.0f, 0.0f}, {0.0f, 1.0f}}},
  };
  for (const auto& c : cases) {
    SCOPED_TRACE(genie::view_heading_name(c.heading));
    em.set_view_direction(c.heading);
    frame(ImVec2(-1.0f, -1.0f)); // lays the view out
    // The gizmo's bounds about its origin (button, knobs, toggles), put 8 px
    // from the view's bottom-left corner.
    float left = 17.0f, bottom = 9.0f;
    for (const genie::vec2 arm : c.arms) {
      left = std::max({left, 12.0f - arm.x * 44.0f, 8.0f - arm.x * 100.0f});
      bottom = std::max({bottom, 12.0f + arm.y * 44.0f, 8.0f + arm.y * 100.0f});
    }
    const genie::vec2 origin{item_min_.x + 8.0f + left, item_min_.y + 392.0f - bottom};
    for (int axis = 0; axis < 3; ++axis) {
      em.set_tile_slice(static_cast<genie::tile_axis>(axis), 0);
      const genie::vec2 knob = origin + c.arms[axis] * 44.0f;
      const genie::vec2 to = knob + c.arms[axis] * 18.0f;
      frame(ImVec2(knob.x, knob.y));
      frame(ImVec2(knob.x, knob.y), true);
      frame(ImVec2(to.x, to.y), true);
      frame(ImVec2(to.x, to.y));
      EXPECT_EQ(em.tile_slice(static_cast<genie::tile_axis>(axis)), 2) << "axis " << axis;
    }
  }
}

// ── Buildings (spec/75_buildings/DESIGN.md section 6) ────────────────────────

TEST_F(TileToolTest, AClickPlacesABuildingAsOneUndoStep) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kHut);
  // What stands in its box goes; the ground under it stays.
  map().set_tiles({{3, 2}}, {1});
  map().set_blocks({{3, 2}}, 0, {*genie::parse_block_shape("cube")});
  stroke({{2, 2}});
  ASSERT_EQ(map().buildings().all().size(), 1U);
  const genie::placed_building b = map().buildings().all()[0];
  EXPECT_EQ(b.at, (tile_coord{2, 2}));
  EXPECT_EQ(b.size, (std::array<int32_t, 3>{2, 1, 2}));
  EXPECT_EQ(map().get_tile({3, 2}), 1);
  EXPECT_FALSE(genie::has_block(map(), {3, 2}, 0));

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(map().buildings().empty());
  EXPECT_TRUE(genie::has_block(map(), {3, 2}, 0)) << "one step gives the blocks back too";
  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  EXPECT_EQ(map().buildings().all().size(), 1U);
  EXPECT_FALSE(genie::has_block(map(), {3, 2}, 0));
}

TEST_F(TileToolTest, ADragPlacesBuildingsWithoutOverlap) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kHut);
  stroke({{0, 0}, {5, 0}});
  std::vector<int32_t> columns;
  for (const auto& b : map().buildings().all())
    columns.push_back(b.at.x);
  EXPECT_EQ(columns, (std::vector<int32_t>{0, 2, 4}));
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(map().buildings().empty()) << "one stroke is one step";

  // Another one in the way refuses it.
  stroke({{2, 2}});
  stroke({{1, 2}});
  stroke({{3, 2}});
  EXPECT_EQ(map().buildings().all().size(), 1U);
}

TEST_F(TileToolTest, ARectangleTakesWholeBuildings) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::rect, kHut);
  stroke({{0, 0}, {4, 1}}); // five columns hold two
  EXPECT_EQ(map().buildings().all().size(), 4U);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_TRUE(map().buildings().empty());
}

TEST_F(TileToolTest, TheBuildingBrushTurnsAndIsPickedFromAnyCell) {
  write_tileset();
  build_scene();
  genie::tile_brush turned = kHut;
  turned.turns = 1;
  use(genie::tile_tool::brush, turned);
  stroke({{1, 1}});
  ASSERT_EQ(map().buildings().all().size(), 1U);
  EXPECT_EQ(map().buildings().all()[0].size, (std::array<int32_t, 3>{1, 2, 2}));
  EXPECT_EQ(map().buildings().all()[0].front(), genie::facing::west);

  use(genie::tile_tool::brush, kTile1);
  stroke({{1, 2}}, /*alt=*/true);
  EXPECT_EQ(ctx_->editor_manager->current_tile_brush(), turned);

  // `]` and `[` turn the brush.
  frame(cell_screen({5, 5}));
  ImGui::GetIO().AddKeyEvent(ImGuiKey_RightBracket, true);
  frame(cell_screen({5, 5}));
  ImGui::GetIO().AddKeyEvent(ImGuiKey_RightBracket, false);
  frame(cell_screen({5, 5}));
  EXPECT_EQ(ctx_->editor_manager->current_tile_brush().turns, 2);
}

TEST_F(TileToolTest, TheEraserTakesAWholeBuildingFromAnyCellOrPixel) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kHut);
  stroke({{2, 4}}); // drawn from row 4 up to row 2: two levels
  use(genie::tile_tool::erase, kTile1); // whatever the brush
  stroke({{3, 4}});
  EXPECT_TRUE(map().buildings().empty());
  ctx_->editor_manager->undo(*ctx_);
  ASSERT_EQ(map().buildings().all().size(), 1U);
  stroke({{2, 2}}); // its roof
  EXPECT_TRUE(map().buildings().empty());
  ctx_->editor_manager->undo(*ctx_);
  stroke({{2, 1}}); // past it
  EXPECT_EQ(map().buildings().all().size(), 1U);

  // And one with a picture, where the picture is.
  use(genie::tile_tool::brush, kBooth);
  stroke({{6, 4}});
  ASSERT_EQ(map().buildings().all().size(), 2U);
  use(genie::tile_tool::erase, kBooth);
  stroke({{6, 4}});
  EXPECT_EQ(map().buildings().all().size(), 1U);
}

TEST_F(TileToolTest, ABuildingTakesThePlaceOfABlockOutOfItsSize) {
  write_tileset();
  build_scene();
  const genie::block_ref cube{*genie::parse_block_shape("cube")};
  // As the brush stands, and a quarter further.
  for (const int32_t level : {0, 1}) {
    map().set_blocks({{-4, 0}, {-3, 0}}, level, cube);
    map().set_blocks({{4, 3}, {4, 4}}, level, cube);
    map().set_blocks({{-5, 5}, {-4, 5}, {-3, 5}}, level, cube); // another size
  }
  use(genie::tile_tool::brush, kHut);
  stroke({{-3, 0}}); // the south face of its lowest level, right half
  ASSERT_EQ(map().buildings().all().size(), 1U);
  EXPECT_EQ(map().buildings().all()[0].at, (tile_coord{-4, 0}));
  EXPECT_FALSE(genie::has_block(map(), {-4, 0}, 1));
  stroke({{4, 4}});
  ASSERT_EQ(map().buildings().all().size(), 2U);
  const genie::placed_building* turned = map().buildings().at({4, 3}, 1);
  ASSERT_TRUE(turned);
  EXPECT_EQ(turned->at, (tile_coord{4, 3}));
  EXPECT_EQ(turned->turns, 1);
  stroke({{-4, 5}});
  const genie::placed_building* over = map().buildings().at({-4, 5}, 0);
  ASSERT_TRUE(over);
  EXPECT_EQ(over->at, (tile_coord{-4, 5})) << "where the pointer is";
  EXPECT_TRUE(genie::has_block(map(), {-5, 5}, 0));
}

TEST_F(TileToolTest, NothingElseIsPaintedIntoABuilding) {
  write_tileset();
  build_scene();
  use(genie::tile_tool::brush, kHut);
  stroke({{2, 2}});
  ctx_->editor_manager->set_tile_surface(genie::tile_surface::wall);
  use(genie::tile_tool::brush, kTile1);
  stroke({{2, 2}});
  EXPECT_EQ(map().get_tile({2, 2}, std::nullopt, {genie::tile_face::south, 0}), 0);
  ctx_->editor_manager->set_blocks_mode(true);
  genie::block_brush brush;
  brush.on_surface = false;
  ctx_->editor_manager->set_block_brush(brush);
  stroke({{1, 2}, {2, 2}});
  EXPECT_TRUE(genie::has_block(map(), {1, 2}, 0));
  EXPECT_FALSE(genie::has_block(map(), {2, 2}, 0));
  // The eraser of the Blocks mode takes the building.
  ctx_->editor_manager->set_tile_tool(genie::tile_tool::erase);
  stroke({{3, 2}});
  EXPECT_TRUE(map().buildings().empty());
}

TEST_F(TileToolTest, ASideViewPlacesABuildingOnItsSlice) {
  write_tileset();
  build_scene();
  ctx_->editor_manager->set_view_pitch(genie::view_pitch::side);
  ctx_->editor_manager->set_tile_slice(genie::tile_axis::row, 3);
  use(genie::tile_tool::brush, kHut);
  stroke({{2, -2}}); // column 2, level 1
  ASSERT_EQ(map().buildings().all().size(), 1U);
  EXPECT_EQ(map().buildings().all()[0].at, (tile_coord{2, 3}));
  EXPECT_EQ(map().buildings().all()[0].level, 1);
}
