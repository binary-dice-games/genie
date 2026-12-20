// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include <cmath>

#include "src/scene/scene.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_registry.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::tile_coord;

namespace {

struct TilemapDraw : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
  }

  std::filesystem::path temp(const std::string& ext) {
    static std::atomic<int> n{0};
    return std::filesystem::temp_directory_path() /
        ("genie_tilemap_draw_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()) + "_" +
         std::to_string(n++) + ext);
  }

  /// An atlas with "a" (16x16), "tall" (16x32) and animation "w_flow"
  /// frames 1-3.
  std::shared_ptr<genie::atlas_asset> atlas() {
    auto p = temp(".atlas");
    std::ofstream(p, std::ios::binary) << bdg::genie::test::baked_atlas(R"({"page_size": 256, "channels": {"albedo": 1}, "images": [
      {"name": "a", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16},
      {"name": "tall", "page": 0, "x": 16, "y": 0, "w": 16, "h": 32},
      {"name": "w_flow_02", "page": 0, "x": 32, "y": 0, "w": 16, "h": 16, "anim": "w_flow", "frame": 2},
      {"name": "w_flow_01", "page": 0, "x": 48, "y": 0, "w": 16, "h": 16, "anim": "w_flow", "frame": 1},
      {"name": "w_flow_03", "page": 0, "x": 64, "y": 0, "w": 16, "h": 16, "anim": "w_flow", "frame": 3}]})");
    auto a = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
    EXPECT_TRUE(a->load_contents(p));
    (*a)["state"_key] = "loaded"_key;
    std::filesystem::remove(p);
    return a;
  }
};

genie::tile_def tile(int32_t id, const std::string& image) {
  genie::tile_def t;
  t.id = id;
  t.image = image;
  return t;
}

} // namespace

TEST_F(TilemapDraw, OrthogonalImageAnchoredBottomLeft) {
  genie::tile_grid grid{genie::tile_orientation::Orthogonal, {32, 32}};
  // A 16x32 px image in a 16 px tileset drawn at 32 world units per cell.
  genie::rect r = genie::tile_image_rect(grid, {16, 16}, {1, 2}, {16, 32});
  EXPECT_FLOAT_EQ(r.min.x, 32.0f);
  EXPECT_FLOAT_EQ(r.max.x, 64.0f);
  EXPECT_FLOAT_EQ(r.max.y, 96.0f);  // cell bottom
  EXPECT_FLOAT_EQ(r.min.y, 32.0f);  // two cells tall
}

TEST_F(TilemapDraw, IsometricImageAnchoredBottomCentre) {
  genie::tile_grid grid{genie::tile_orientation::Isometric, {64, 32}};
  genie::rect r = genie::tile_image_rect(grid, {64, 32}, {0, 0}, {64, 64});
  EXPECT_FLOAT_EQ(r.min.x, -32.0f);
  EXPECT_FLOAT_EQ(r.max.x, 32.0f);
  EXPECT_FLOAT_EQ(r.max.y, 32.0f);
  EXPECT_FLOAT_EQ(r.min.y, -32.0f);
}

TEST_F(TilemapDraw, AnimatedTileAdvancesWithClock) {
  auto a = atlas();
  genie::tile_def t = tile(1, "w_flow_01");
  t.animation = "w_flow";
  t.frame_rate = 2.0f;
  EXPECT_EQ(genie::tile_frame_image(t, *a, 0.0), "w_flow_01");
  EXPECT_EQ(genie::tile_frame_image(t, *a, 0.6), "w_flow_02");
  EXPECT_EQ(genie::tile_frame_image(t, *a, 1.2), "w_flow_03");
  EXPECT_EQ(genie::tile_frame_image(t, *a, 1.6), "w_flow_01");  // wraps
  t.animation = "missing";
  EXPECT_EQ(genie::tile_frame_image(t, *a, 5.0), "w_flow_01");
}

TEST_F(TilemapDraw, ChunksAreQuadTreeEntriesAndCollapseOnDepthLayers) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  map->set_tiles({{0, 0}, {20, 0}}, {1, 1});  // chunks (0, 0) and (1, 0)
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto all = lyr->query({{-1000, -1000}, {1000, 1000}});
  ASSERT_EQ(all.size(), 2u);
  for (const auto& c : all)
    EXPECT_EQ(c.cell_index, genie::kTilemapChunkCell);
  auto first = lyr->query({{5, 5}, {6, 6}});
  ASSERT_EQ(first.size(), 1u);
  EXPECT_EQ(first[0].tile_x, 0);

  genie::tilemap_visibility vis;
  genie::expand_tilemap_cells(*lyr, all, {{-1000, -1000}, {1000, 1000}}, vis);
  ASSERT_EQ(all.size(), 1u);
  EXPECT_EQ(all[0].cell_index, genie::kTilemapCell);
  EXPECT_EQ(vis[obj.get()].size(), 2u);

  // A new chunk is indexed after set_tiles().
  map->set_tiles({{-40, 0}}, {1});
  EXPECT_EQ(lyr->query({{-1000, -1000}, {1000, 1000}}).size(), 3u);
}

TEST_F(TilemapDraw, VisibleTilesAreCulledAndOrdered) {
  auto a = atlas();
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  def.tiles = {tile(1, "a"), tile(2, "tall")};
  def.next_tile_id = 3;
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;

  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->set_tiles({{2, 1}, {0, 0}, {1, 0}, {40, 0}}, {2, 1, 1, 1});
  EXPECT_TRUE(genie::visible_tiles(*map, {{0, 0}}, {{0, 0}, {100, 100}}, 0.0).empty());  // not resolved yet
  map->use_assets(ts, a);
  auto tiles = genie::visible_tiles(*map, {{0, 0}, {2, 0}}, {{0, 0}, {100, 100}}, 0.0);
  ASSERT_EQ(tiles.size(), 3u);  // (40, 0) is in a chunk not listed
  EXPECT_EQ(tiles[0].cell, (tile_coord{0, 0}));
  EXPECT_EQ(tiles[1].cell, (tile_coord{1, 0}));
  EXPECT_EQ(tiles[2].cell, (tile_coord{2, 1}));
  EXPECT_EQ(*tiles[2].image, "tall");
  EXPECT_FLOAT_EQ(tiles[2].local.min.y, 0.0f);  // 32 px tall, bottom at y = 32
  // A view rect covering only cell (1, 0) culls the others.
  auto one = genie::visible_tiles(*map, {{0, 0}}, {{17, 1}, {30, 14}}, 0.0);
  ASSERT_EQ(one.size(), 1u);
  EXPECT_EQ(one[0].cell, (tile_coord{1, 0}));
}

TEST_F(TilemapDraw, OverhangGrowsChunkEntries) {
  auto a = atlas();
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  def.tiles = {tile(1, "tall")};
  def.next_tile_id = 2;
  ts->set_definition(def);
  EXPECT_EQ(ts->overhang(a.get())[1], 16.0f);  // 16 px above the cell

  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map->set_tiles({{0, 0}}, {1});
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->use_assets(ts, a);
  map->update_geometry(42, {0, 16, 0, 0});
  lyr->mark_dirty(*obj);
  // A point 8 units above the chunk still finds it.
  EXPECT_EQ(lyr->query({{4, -8}, {4, -8}}).size(), 1u);
}

TEST_F(TilemapDraw, YSortLayerExpandsToTiles) {
  auto a = atlas();
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  def.tiles = {tile(1, "a")};
  def.next_tile_id = 2;
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["sort_mode"_key] = "YSort"_key;
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map->set_tiles({{0, 0}, {1, 3}}, {1, 1});
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->use_assets(ts, a);
  auto cells = lyr->query({{-100, -100}, {100, 100}});
  genie::tilemap_visibility vis;
  genie::expand_tilemap_cells(*lyr, cells, {{-100, -100}, {100, 100}}, vis);
  ASSERT_EQ(cells.size(), 2u);
  for (const auto& c : cells)
    EXPECT_EQ(c.cell_index, genie::kTilemapTileCell);
}

// ── Per-tile sorting (spec/30_tilemaps step 10) ──────────────────────────────

namespace {

/// A YSort layer with a 16 px tilemap (tiles at rows 0 and 3) and a
/// character whose sort point is at y = @p char_y.
struct ysort_fixture {
  std::shared_ptr<genie::layer> lyr;
  std::shared_ptr<genie::object> map_obj;
  std::shared_ptr<genie::object> character;
  std::shared_ptr<genie::tilemap_component> map;
};

/// With @p sprite the tiles are a `TileSpriteComponent` sorted per tile.
ysort_fixture make_ysort(
    std::shared_ptr<genie::atlas_asset> a, float char_y, const char* sort_offset = nullptr, bool sprite = false) {
  ysort_fixture f;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  def.tiles = {tile(1, "a")};
  def.next_tile_id = 2;
  if (sort_offset) {
    def.schema.push_back({"sort_offset", genie::tile_property_type::FloatList, std::vector<float>{0, 0}});
    def.tiles[0].properties["sort_offset"] = std::vector<float>{0.0f, std::stof(sort_offset)};
  }
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  f.lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*f.lyr)["sort_mode"_key] = "YSort"_key;
  f.map_obj = genie::object::create("Map");
  const bdg::bison::key_t component = sprite ? "TileSpriteComponent"_key : "TilemapComponent"_key;
  if (sprite)
    f.map = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, component);
  else
    f.map = dynamic::instantiate<genie::tilemap_component>("genie"_key, component);
  if (sprite)
    (*f.map)["sort_per_tile"_key] = true;
  f.map->set_tiles({{0, 0}, {0, 3}}, {1, 1});
  f.map_obj->set_component(component, dynamic_ptr{std::static_pointer_cast<dynamic>(f.map)});
  f.character = genie::object::create("Hero");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(8.0f, char_y);
  f.character->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  f.lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(f.map_obj)});
  f.lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(f.character)});
  f.map->use_assets(ts, a);
  return f;
}

std::vector<genie::mesh_cell_ref> sorted_cells(ysort_fixture& f) {
  auto cells = f.lyr->query({{-100, -100}, {100, 100}});
  genie::tilemap_visibility vis;
  genie::expand_tilemap_cells(*f.lyr, cells, {{-100, -100}, {100, 100}}, vis);
  cells.push_back({f.character.get(), 0});  // stands in for the hero's mesh cell
  genie::sort_cells(*f.lyr, cells);
  return cells;
}

} // namespace

TEST_F(TilemapDraw, AMapsFloorRowsInFrontOfTheSliceAreLeftOut) {
  auto f = make_ysort(atlas(), 40.0f); // tiles in rows 0 and 3
  const genie::rect everything{{-100, -100}, {100, 100}};
  const auto chunks = f.map->chunk_coords();
  EXPECT_EQ(genie::visible_tiles(*f.map, chunks, everything, 0.0).size(), 2u);
  const auto sliced = genie::visible_tiles(*f.map, chunks, everything, 0.0, genie::view_heading::north, 32.0f);
  ASSERT_EQ(sliced.size(), 1u);
  EXPECT_EQ(sliced[0].cell.y, 0);
}

TEST_F(TilemapDraw, FloorsAreTheGroundUnderTheCharacter) {
  // Row 3's sort point (y = 64) is below the hero's (40); it is ground all
  // the same (spec/57_one_tilemap_model/DESIGN.md section 3.4).
  auto f = make_ysort(atlas(), 40.0f);
  auto cells = sorted_cells(f);
  ASSERT_EQ(cells.size(), 3u);
  EXPECT_EQ(cells[0].tile_y, 0);
  EXPECT_EQ(cells[1].tile_y, 3);
  EXPECT_EQ(cells[2].obj, f.character.get());
}

TEST_F(TilemapDraw, TileSpriteEntriesInterleaveWithCharacter) {
  // Row 0's sort point is y = 16, row 3's y = 64; the hero stands at 40.
  auto f = make_ysort(atlas(), 40.0f, nullptr, true);
  auto cells = sorted_cells(f);
  ASSERT_EQ(cells.size(), 3u);
  EXPECT_EQ(cells[0].cell_index, genie::kTilemapTileCell);
  EXPECT_EQ(cells[0].tile_y, 0);
  EXPECT_EQ(cells[1].obj, f.character.get());
  EXPECT_EQ(cells[2].tile_y, 3);
}

TEST_F(TilemapDraw, TileSortOffsetMovesSortPoint) {
  // A sort offset of -40 lifts row 3's sort point to y = 24, above the hero.
  auto f = make_ysort(atlas(), 40.0f, "-40", true);
  auto cells = sorted_cells(f);
  ASSERT_EQ(cells.size(), 3u);
  EXPECT_EQ(cells[2].obj, f.character.get());
}

TEST_F(TilemapDraw, IndexLayerTilemapIsOneEntry) {
  auto f = make_ysort(atlas(), 40.0f);
  (*f.lyr)["sort_mode"_key] = "Index"_key;
  auto cells = sorted_cells(f);
  ASSERT_EQ(cells.size(), 2u);
  EXPECT_TRUE(cells[0].cell_index == genie::kTilemapCell || cells[1].cell_index == genie::kTilemapCell);
}

TEST_F(TilemapDraw, IsometricTileSortPointIsBottomVertex) {
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.orientation = genie::tile_orientation::Isometric;
  def.grid.tile_size = {64, 32};
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map->use_assets(ts, atlas());
  genie::vec2 p = genie::tile_sort_point(*map, {0, 0});
  EXPECT_FLOAT_EQ(p.x, 0.0f);
  EXPECT_FLOAT_EQ(p.y, 32.0f);
  p = genie::tile_sort_point(*map, {1, 0});
  EXPECT_FLOAT_EQ(p.x, 32.0f);
  EXPECT_FLOAT_EQ(p.y, 48.0f);
}

// A tilemap loaded from disk has no component_owner back-pointer (it is
// never serialized); the layer binds it, so the map draws at its object's
// position instead of the origin.
TEST_F(TilemapDraw, LayerBindsOwnerOfDeserializedTilemap) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  pose->set_position(100.0f, -50.0f);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  map->set_tiles({{0, 0}}, {1});
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->setUserdata(nullptr);  // as after scene::load()
  ASSERT_EQ(map->owner(), nullptr);

  lyr->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  ASSERT_EQ(lyr->query({{-1000, -1000}, {1000, 1000}}).size(), 1u);
  EXPECT_EQ(map->owner(), obj.get());
  const genie::vec2 origin = map->world_transform().apply({0.0f, 0.0f});
  EXPECT_FLOAT_EQ(origin.x, 100.0f);
  EXPECT_FLOAT_EQ(origin.y, -50.0f);
  EXPECT_EQ(lyr->query({{100, -50}, {101, -49}}).size(), 1u);
}

// ── Animated tilemaps (spec/45_animated_tilemap) ─────────────────────────────

TEST_F(TilemapDraw, AnimationWithoutLoopHoldsTheLastFrame) {
  auto a = atlas();
  genie::tile_def t = tile(1, "w_flow_01");
  t.animation = "w_flow";
  t.frame_rate = 2.0f;
  EXPECT_EQ(genie::tile_frame_image(t, *a, 0.6, false), "w_flow_02");
  EXPECT_EQ(genie::tile_frame_image(t, *a, 9.0, false), "w_flow_03");
}

TEST_F(TilemapDraw, ATileSpriteKeepsOneEntryOnYSortLayersAndAMapOnePerTile) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["sort_mode"_key] = "YSort"_key;
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto sprite = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  (*sprite)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  sprite->set_tiles({{0, 0}, {20, 0}}, {1, 1});
  obj->set_component("TileSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  lyr->add_object("sprite"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto cells = lyr->query({{-1000, -1000}, {1000, 1000}});
  genie::tilemap_visibility vis;
  genie::expand_tilemap_cells(*lyr, cells, {{-1000, -1000}, {1000, 1000}}, vis);
  ASSERT_EQ(cells.size(), 1u);
  EXPECT_EQ(cells[0].cell_index, genie::kTilemapCell);

  // A tilemap's floors are cells of their own: the ground (spec/57 DESIGN 3.4).
  auto ground = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  map->set_tiles({{0, 0}, {20, 0}}, {1, 1});
  ground->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  auto lyr2 = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr2)["sort_mode"_key] = "YSort"_key;
  lyr2->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  cells = lyr2->query({{-1000, -1000}, {1000, 1000}});
  genie::tilemap_visibility vis2;
  genie::expand_tilemap_cells(*lyr2, cells, {{-1000, -1000}, {1000, 1000}}, vis2);
  for (const auto& c : cells)
    EXPECT_NE(c.cell_index, genie::kTilemapCell);
}

TEST_F(TilemapDraw, SwitchingPageReindexesTheQuadTree) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->set_tiles({{0, 0}}, {1});
  map->add_page("far");
  map->set_tiles({{100, 0}}, {1}, "far");

  const genie::rect near_rect{{5, 5}, {6, 6}};
  EXPECT_EQ(lyr->query(near_rect).size(), 1u);
  map->set_page("far");
  EXPECT_TRUE(lyr->query(near_rect).empty());
  EXPECT_EQ(lyr->query({{1005, 5}, {1006, 6}}).size(), 1u);
}

// -- Volume draw order (spec/53_view_directions/DESIGN.md section 3.6) ------

TEST(VolumeDrawOrder, SideWallsSplitARowTowardTheCameraColumn) {
  using genie::volume_item;
  const genie::volume_rows rows{0.0f, 10.0f, 0.0f};
  const std::vector<volume_item> items{
      {false, false, {-5.0f, 15.0f}, 0},   // 0: object in the camera's interval
      {true, true, {-20.0f, 15.0f}, 0},    // 1: side wall, left
      {false, false, {-30.0f, 18.0f}, 0},  // 2: object behind that wall
      {false, false, {-10.0f, 12.0f}, 0},  // 3: object on the camera side of it
      {true, false, {-25.0f, 20.0f}, 0},   // 4: face-on wall on the near line
      {false, false, {0.0f, 25.0f}, 0},    // 5: object one row nearer
      {false, false, {0.0f, 10.0f}, 0},    // 6: object on a line: the farther row
      {true, false, {-25.0f, 20.0f}, 1},   // 7: the wall above 4
  };
  EXPECT_EQ(genie::volume_draw_order(items, rows), (std::vector<size_t>{6, 2, 1, 3, 0, 4, 7, 5}));
}

// A top face covers the walls of its block and is covered by walls standing on
// it (spec/53_view_directions DESIGN 4.1).
TEST(VolumeDrawOrder, TopFaceLiesBetweenTheLevelsOfItsRow) {
  const genie::volume_rows rows{0.0f, 32.0f, 0.0f};
  const std::vector<genie::volume_item> items = {
      {true, false, {16.0f, 16.0f}, 1, true},  // top of the block
      {true, false, {16.0f, 32.0f}, 1, false}, // a wall standing on its near edge
      {true, false, {16.0f, 32.0f}, 0, false}, // the block's face
      {true, false, {16.0f, 64.0f}, 0, false}, // a wall of the nearer row
  };
  EXPECT_EQ(genie::volume_draw_order(items, rows), (std::vector<size_t>{2, 0, 1, 3}));
}

// -- Faces a view can show (spec/55_side_view/DESIGN.md section 3.2) ---------

TEST(TilemapFaceViewTest, HiddenFacePlanesAreLeftOut) {
  using genie::face_bit;
  using genie::tile_face;
  genie::view_2d v;
  const genie::face_set floor = face_bit(tile_face::floor), south = face_bit(tile_face::south),
                        west = face_bit(tile_face::west), east = face_bit(tile_face::east);
  EXPECT_EQ(genie::face_view_of(v).faces, floor | south | genie::kRampFaces);
  v.pitch = genie::view_pitch::side;
  EXPECT_EQ(genie::face_view_of(v).faces, south);
  EXPECT_FALSE(genie::face_view_of(v).cull_sides);
  v.perspective = 0.3f;
  EXPECT_EQ(genie::face_view_of(v).faces, floor | south | east | west | genie::kRampFaces);
  EXPECT_TRUE(genie::face_view_of(v).cull_sides);
  v.perspective = 0.0f;
  v.heading = genie::view_heading::east;
  EXPECT_EQ(genie::face_view_of(v).faces, west);
  v.pitch = genie::view_pitch::top;
  EXPECT_EQ(genie::face_view_of(v).faces, floor | west | genie::kRampFaces);
}

// -- Ramps (spec/54_tilemap_levels/DESIGN.md sections 3.1, 3.3) ---------------

TEST_F(TilemapDraw, ARampSlopesFromItsLowToItsHighEdgeWithTheImageTopUphill) {
  auto a = atlas();
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  def.tiles = {tile(1, "a")};
  def.next_tile_id = 2;
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->use_assets(ts, a);
  // Two cells rising east from level 1: each rises half a level (8 units).
  map->set_tiles({{0, 0}, {1, 0}}, {1, 1}, std::nullopt, {genie::tile_face::ramp_east, 1});

  const auto walls = genie::visible_walls(*map, {{0, 0}}, 0.0);
  ASSERT_EQ(walls.size(), 2u);
  const genie::wall_draw& second = walls[0].cell.x == 1 ? walls[0] : walls[1];
  EXPECT_TRUE(second.flat());
  EXPECT_TRUE(second.ramp());
  EXPECT_FLOAT_EQ(second.bottom, 24.0f);
  EXPECT_FLOAT_EQ(second.top, 32.0f);
  // Image top (ground[0], ground[1]) is the east edge x = 32, at the top.
  EXPECT_FLOAT_EQ(second.ground[0].x, 32.0f);
  EXPECT_FLOAT_EQ(second.ground[1].x, 32.0f);
  EXPECT_FLOAT_EQ(second.ground[2].x, 16.0f);
  EXPECT_FLOAT_EQ(second.ground[3].x, 16.0f);
  EXPECT_EQ(second.heights, (std::array<float, 4>{32.0f, 32.0f, 24.0f, 24.0f}));

  // A ground-level ramp is ground: it comes before the row's objects.
  const auto item = genie::wall_volume_item(*map, {0, 0}, {genie::tile_face::ramp_east, 0}, genie::view_heading::north);
  EXPECT_TRUE(item.top);
  const std::vector<genie::volume_item> items = {{false, false, {8.0f, 8.0f}, 0}, item};
  EXPECT_EQ(genie::volume_draw_order(items, {0.0f, 16.0f, 0.0f}), (std::vector<size_t>{1, 0}));
}

// -- Hidden planes are not visited (spec/55_side_view/DESIGN.md section 3.2) --

namespace {

/// A tileset of one 16 px tile "a".
std::shared_ptr<genie::tileset_asset> one_tile_set() {
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  def.tiles = {tile(1, "a")};
  def.next_tile_id = 2;
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  return ts;
}

} // namespace

TEST_F(TilemapDraw, ASideViewSeesAMapsFloorEdgeOnAndATileSpritesTiles) {
  auto a = atlas();
  auto ts = one_tile_set();
  const genie::rect everything{{-1000, -1000}, {1000, 1000}};
  genie::view_2d side;
  side.pitch = genie::view_pitch::side;
  const genie::face_view seen = genie::face_view_of(side);

  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->use_assets(ts, a);
  map->set_tiles({{0, 0}, {1, 0}}, {1, 1});
  EXPECT_EQ(genie::visible_tiles(*map, {{0, 0}}, everything, 0.0, genie::face_view{}).size(), 2u);
  EXPECT_TRUE(genie::visible_tiles(*map, {{0, 0}}, everything, 0.0, seen).empty());
  side.perspective = 0.3f; // floors are seen from above the focus
  EXPECT_EQ(genie::visible_tiles(*map, {{0, 0}}, everything, 0.0, genie::face_view_of(side)).size(), 2u);

  auto sprite_obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto sprite = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  sprite_obj->set_component("TileSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  sprite->use_assets(ts, a);
  sprite->set_tiles({{0, 0}}, {1});
  EXPECT_EQ(genie::visible_tiles(*sprite, {{0, 0}}, everything, 0.0, seen).size(), 1u);
}

TEST_F(TilemapDraw, OnlyTheFacesAViewShowsAreBuilt) {
  auto a = atlas();
  auto ts = one_tile_set();
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->use_assets(ts, a);
  map->set_tiles({{0, 0}}, {1}, std::nullopt, {genie::tile_face::south, 0});
  map->set_tiles({{0, 0}}, {1}, std::nullopt, {genie::tile_face::north, 0});
  map->set_tiles({{0, 0}}, {1}, std::nullopt, {genie::tile_face::floor, 1});
  // Looking north from above: the south face and the upper floor.
  auto walls = genie::visible_walls(*map, {{0, 0}}, 0.0, genie::face_view_of(genie::view_2d{}));
  ASSERT_EQ(walls.size(), 2u);
  for (const genie::wall_draw& w : walls)
    EXPECT_NE(w.at.face, genie::tile_face::north);
  // From the side: the south face only.
  genie::view_2d side;
  side.pitch = genie::view_pitch::side;
  walls = genie::visible_walls(*map, {{0, 0}}, 0.0, genie::face_view_of(side));
  ASSERT_EQ(walls.size(), 1u);
  EXPECT_EQ(walls[0].at.face, genie::tile_face::south);
  // A chunk listed twice is visited once.
  EXPECT_EQ(genie::visible_walls(*map, {{0, 0}, {0, 0}}, 0.0, genie::face_view_of(side)).size(), 1u);
}

TEST_F(TilemapDraw, SideFacesTurnedAwayFromTheEyeAreSkippedCellByCell) {
  auto a = atlas();
  auto ts = one_tile_set();
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->use_assets(ts, a);
  // West faces at x = 0, 16, 32 and 48, all in chunk (0, 0).
  map->set_tiles({{0, 0}, {1, 0}, {2, 0}, {3, 0}}, {1, 1, 1, 1}, std::nullopt, {genie::tile_face::west, 0});
  genie::view_2d view;
  view.perspective = 0.3f;
  view.camera = {24.0f, 0.0f};
  const auto walls = genie::visible_walls(*map, {{0, 0}}, 0.0, genie::face_view_of(view));
  // Only the faces right of the eye point toward it.
  ASSERT_EQ(walls.size(), 2u);
  EXPECT_EQ(walls[0].cell.x, 2);
  EXPECT_EQ(walls[1].cell.x, 3);
}

TEST_F(TilemapDraw, AChunkWhollyInFrontOfTheSliceIsSkipped) {
  auto f = make_ysort(atlas(), 40.0f); // tiles in rows 0 and 3
  f.map->set_tiles({{0, 20}}, {1});    // chunk (0, 1), rows 16-31
  const genie::rect everything{{-1000, -1000}, {1000, 1000}};
  const auto chunks = f.map->chunk_coords();
  ASSERT_EQ(chunks.size(), 2u);
  genie::face_view view;
  view.near_row = 100.0f; // y = 100: the second chunk (y >= 256) is in front
  const auto tiles = genie::visible_tiles(*f.map, chunks, everything, 0.0, view);
  ASSERT_EQ(tiles.size(), 2u);
  for (const genie::tile_draw& t : tiles)
    EXPECT_LT(t.cell.y, 16);
}

TEST_F(TilemapDraw, PlacesPutEveryTileOnItsBottomEdgePlusItsOffset) {
  auto f = make_ysort(atlas(), 40.0f, "4"); // 16 px cells, id 1 sorts 4 lower
  const genie::tilemap_places places(*f.map, genie::view_heading::north);
  const genie::vec2 first = places.sort_point({0, 0}), second = places.sort_point({0, 3});
  EXPECT_FLOAT_EQ(first.x, 8.0f);
  EXPECT_FLOAT_EQ(first.y, 20.0f);
  EXPECT_FLOAT_EQ(second.y, 68.0f); // the same id, from the cache
  const genie::vec2 empty = places.sort_point({5, 5});
  EXPECT_FLOAT_EQ(empty.x, 88.0f);
  EXPECT_FLOAT_EQ(empty.y, 96.0f);
}

TEST_F(TilemapDraw, FilteringEveryFaceGivesWhatTheViewBuilds) {
  auto a = atlas();
  auto ts = one_tile_set();
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->use_assets(ts, a);
  std::vector<tile_coord> cells;
  for (int y = 0; y < 40; y += 3)
    for (int x = 0; x < 40; x += 2)
      cells.push_back({x, y});
  for (auto f : {genie::tile_face::south, genie::tile_face::north, genie::tile_face::west, genie::tile_face::east})
    for (int level = 0; level < 2; ++level)
      map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {f, level});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::floor, 1});
  const auto every = map->chunk_coords(std::nullopt, {genie::tile_face::south, 0});
  const auto all = genie::visible_walls(*map, every, 0.0);
  const std::vector<tile_coord> some{{1, 0}, {0, 1}};

  genie::view_2d persp;
  persp.perspective = 0.3f;
  persp.camera = {300.0f, 200.0f};
  genie::view_2d side;
  side.pitch = genie::view_pitch::side;
  side.near_row = 300.0f;
  genie::view_2d east;
  east.heading = genie::view_heading::east;
  for (const genie::view_2d& v : {persp, side, east}) {
    const genie::face_view fv = genie::face_view_of(v);
    const auto built = genie::visible_walls(*map, some, 0.0, fv);
    const auto filtered = genie::filter_walls(all, some, fv);
    ASSERT_EQ(filtered.size(), built.size());
    ASSERT_FALSE(built.empty());
    for (size_t i = 0; i < built.size(); ++i) {
      EXPECT_EQ(filtered[i].cell.x, built[i].cell.x);
      EXPECT_EQ(filtered[i].cell.y, built[i].cell.y);
      EXPECT_EQ(filtered[i].at, built[i].at);
    }
  }
}

TEST_F(TilemapDraw, RunsOfCellsResolveAsOneCellAtATime) {
  auto f = make_ysort(atlas(), 40.0f); // tiles at (0, 0) and (0, 3)
  const std::vector<tile_coord> run{{0, 3}, {4, 4}, {0, 0}};
  const auto tiles = genie::tiles_at(*f.map, run, 0.0);
  ASSERT_EQ(tiles.size(), 2u); // the empty cell is skipped, the order kept
  EXPECT_EQ(tiles[0].cell.y, 3);
  EXPECT_EQ(tiles[1].cell.y, 0);
  const auto one = genie::tile_at(*f.map, {0, 3}, 0.0);
  ASSERT_EQ(one.size(), 1u);
  EXPECT_EQ(*one[0].image, *tiles[0].image);
  EXPECT_FLOAT_EQ(one[0].local.min.y, tiles[0].local.min.y);

  auto ts = one_tile_set();
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->use_assets(ts, atlas());
  const genie::face_ref south{genie::tile_face::south, 0}, west{genie::tile_face::west, 1};
  map->set_tiles({{2, 2}}, {1}, std::nullopt, south);
  map->set_tiles({{3, 2}}, {1}, std::nullopt, west);
  const auto walls = genie::walls_at(*map, {{{3, 2}, west}, {{2, 2}, west}, {{2, 2}, south}}, 0.0);
  ASSERT_EQ(walls.size(), 2u);
  EXPECT_EQ(walls[0].at, west);
  EXPECT_EQ(walls[1].at, south);
  const auto single = genie::wall_at(*map, {3, 2}, west, 0.0);
  ASSERT_EQ(single.size(), 1u);
  EXPECT_FLOAT_EQ(single[0].top, walls[0].top);
}

TEST_F(TilemapDraw, ATileEditReindexesOnlyItsChunk) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->set_tiles({{0, 0}, {20, 0}}, {1, 1}); // chunks (0, 0), (1, 0)
  const genie::rect everything{{-10000, -10000}, {10000, 10000}};
  ASSERT_EQ(lyr->query(everything).size(), 2u);

  map->set_tiles({{40, 0}}, {1}); // a new chunk (2, 0)
  EXPECT_EQ(lyr->query(everything).size(), 3u);
  EXPECT_EQ(lyr->query({{405, 5}, {406, 6}}).size(), 1u);
  map->set_tiles({{20, 0}}, {0}); // chunk (1, 0) empties
  auto left = lyr->query(everything);
  ASSERT_EQ(left.size(), 2u);
  for (const auto& c : left)
    EXPECT_NE(c.tile_x, 1);
  EXPECT_TRUE(lyr->query({{205, 5}, {206, 6}}).empty());
  // A wall chunk joins the floor's entry; a wall two levels up grows every
  // entry by two cells, so chunk (0, 0) is found 15 units above itself.
  map->set_tiles({{1, 1}}, {1}, std::nullopt, {genie::tile_face::south, 1});
  EXPECT_EQ(lyr->query(everything).size(), 2u);
  EXPECT_EQ(lyr->query({{405, -15}, {406, -14}}).size(), 1u);
  EXPECT_EQ(lyr->query({{5, -15}, {6, -14}}).size(), 1u);
}
