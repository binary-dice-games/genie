// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include <cmath>

#include "src/scene/scene.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <set>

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

TEST_F(TilemapDraw, ImageAnchoredBottomLeft) {
  genie::tile_grid grid{{32, 32}};
  // A 16x32 px image in a 16 px tileset drawn at 32 world units per cell.
  genie::rect r = genie::tile_image_rect(grid, {16, 16}, {1, 2}, {16, 32});
  EXPECT_FLOAT_EQ(r.min.x, 32.0f);
  EXPECT_FLOAT_EQ(r.max.x, 64.0f);
  EXPECT_FLOAT_EQ(r.max.y, 96.0f);  // cell bottom
  EXPECT_FLOAT_EQ(r.min.y, 32.0f);  // two cells tall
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
  EXPECT_EQ(genie::tile_frame_image(t, *a, -0.1), "w_flow_03");  // and backwards
  t.animation = "missing";
  EXPECT_EQ(genie::tile_frame_image(t, *a, 5.0), "w_flow_01");
}

TEST_F(TilemapDraw, TileImagesAreCachedPerDefinitionAndAtlasLoad) {
  auto a = atlas();
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "w.atlas";
  def.next_tile_id = 4;
  def.tiles = {tile(1, "a"), tile(2, "a"), tile(3, "missing")};
  def.tiles[1].animation = "w_flow";
  def.tiles[1].frame_rate = 2.0f;
  ts->set_definition(def);
  auto name = [&](int32_t id, double time) {
    const int32_t image = ts->image_at(*ts->tile(id), *a, time);
    return image < 0 ? std::string{} : a->image(image).name;
  };
  EXPECT_EQ(name(1, 5.0), "a");
  EXPECT_EQ(name(2, 0.6), "w_flow_02");
  EXPECT_EQ(name(2, -0.1), "w_flow_03");
  EXPECT_EQ(name(3, 0.0), "");
  EXPECT_EQ(ts->frame_count(*ts->tile(1), *a), 0);
  EXPECT_EQ(ts->frame_count(*ts->tile(2), *a), 3);

  def.tiles[0].image = "tall"; // an edited tileset
  ts->set_definition(def);
  EXPECT_EQ(name(1, 0.0), "tall");

  // A rebaked atlas numbers its images anew.
  auto p = temp(".atlas");
  std::ofstream(p, std::ios::binary) << genie::test::baked_atlas(R"({"page_size": 64, "channels": {"albedo": 1},
    "images": [{"name": "x", "page": 0, "x": 0, "y": 0, "w": 8, "h": 8},
               {"name": "tall", "page": 0, "x": 8, "y": 0, "w": 8, "h": 8}]})");
  ASSERT_TRUE(a->load_contents(p));
  std::filesystem::remove(p);
  EXPECT_EQ(name(1, 0.0), "tall");
  EXPECT_EQ(name(2, 0.6), "");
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
  EXPECT_EQ(a->image(tiles[2].image).name, "tall");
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

// spec/67_cull_volumes: a hidden chunk is skipped whole, a mixed one tile by
// tile, and one out of a volume's reach keeps everything.
TEST_F(TilemapDraw, CullVolumesLeaveOutHiddenChunksAndTiles) {
  auto a = atlas();
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  def.tiles = {tile(1, "a")};
  def.next_tile_id = 2;
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  std::vector<genie::tile_coord> cells;
  for (int32_t y = 0; y < 16; ++y)
    for (int32_t x = 0; x < 48; ++x)
      cells.push_back({x, y});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, 0});
  map->use_assets(ts, a);

  // Floors of cells 0..19: chunk (0, 0) and a part of (1, 0).
  genie::cull_volume_set set{16.0f};
  set.add({{{0.0f, 0.0f, -1.0f}, {320.0f, 256.0f, 4.0f}}});
  const genie::map_cull cull = set.for_map(*map);
  EXPECT_EQ(cull.alpha_over({0, 0}, {}), 0.0f);
  EXPECT_FALSE(cull.alpha_over({1, 0}, {}).has_value());
  EXPECT_EQ(cull.alpha_over({2, 0}, {}), 1.0f);
  EXPECT_EQ(cull.alpha_over({0, 0}, {genie::tile_face::south, 0}), 1.0f);

  const genie::rect everything{{-1000, -1000}, {1000, 1000}};
  const std::vector<genie::tile_coord> chunks{{0, 0}, {1, 0}, {2, 0}};
  genie::face_view view;
  view.cull = &cull;
  const auto tiles = genie::visible_tiles(*map, chunks, everything, 0.0, view);
  EXPECT_EQ(tiles.size(), size_t{28 * 16});
  for (const auto& t : tiles)
    EXPECT_GE(t.cell.x, 20);
  const auto all = genie::visible_walls(*map, chunks, 0.0);
  EXPECT_EQ(genie::visible_walls(*map, chunks, 0.0, view).size(), all.size());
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

TEST_F(TilemapDraw, TheGroundIsDrawnOverWhatIsUnderIt) {
  auto f = make_ysort(atlas(), 40.0f);
  f.map->set_tiles({{0, 1}}, {1}, std::nullopt, {genie::tile_face::floor, -1});
  f.map->set_tiles({{0, 1}}, {1}, std::nullopt, {genie::tile_face::floor, 1});
  auto cells = sorted_cells(f);
  ASSERT_EQ(cells.size(), 5u);
  EXPECT_EQ(cells[0].cell_index, genie::kTilemapWallCell);
  EXPECT_EQ(cells[0].level, -1);
  EXPECT_EQ(cells[1].cell_index, genie::kTilemapTileCell);
  EXPECT_EQ(cells[2].cell_index, genie::kTilemapTileCell);

  auto walls = genie::visible_walls(*f.map, f.map->chunk_coords(std::nullopt, {genie::tile_face::floor, 1}), 0.0);
  ASSERT_EQ(walls.size(), 2u);
  EXPECT_EQ(genie::order_walls(*f.map, walls, genie::view_heading::north, {}), 1u);
  EXPECT_EQ(walls.front().at.level, -1);
  // An eye below the ground sees no floor over it.
  EXPECT_EQ(genie::order_walls(*f.map, walls, genie::view_heading::north, {}, -3.0f), 0u);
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
      {true, false, {16.0f, 16.0f}, 1, true, 32.0f},  // top of the block
      {true, false, {16.0f, 32.0f}, 1, false, 32.0f}, // a wall standing on its near edge
      {true, false, {16.0f, 32.0f}, 0, false, 0.0f},  // the block's face
      {true, false, {16.0f, 64.0f}, 0, false, 0.0f},  // a wall of the nearer row
      {false, false, {16.0f, 20.0f}, 0, false, 32.0f}, // an object on the block
      {false, false, {40.0f, 24.0f}, 0, false, 0.0f},  // one on the ground beside it
  };
  EXPECT_EQ(genie::volume_draw_order(items, rows), (std::vector<size_t>{5, 0, 2, 4, 1, 3}));
}

// A ramp on the ground is not the ground: it hides what is behind it and its
// slope covers the foot of the walls beside it (spec/54_tilemap_levels DESIGN
// 3.3).
TEST(VolumeDrawOrder, ARampOnTheGroundCoversTheWallsBehindAndBesideIt) {
  const std::vector<genie::volume_item> items = {
      {true, false, {16.0f, 48.0f}, 0, true, 0.0f, 0.0f, 32.0f}, // the ramp, in the second row
      {true, false, {16.0f, 32.0f}, 0, false, 0.0f},             // the wall behind it
      {true, true, {32.0f, 48.0f}, 0, false, 0.0f},              // the wall on its outer side
      {false, false, {16.0f, 48.0f}, 0, false, 16.0f},           // an object on the ramp
      {false, false, {16.0f, 20.0f}, 0, false, 0.0f},            // an object behind the ramp and the wall
      {true, false, {16.0f, 64.0f}, 0, false, 0.0f},             // a wall in front of it
  };
  const std::vector<size_t> expected{4, 1, 2, 0, 3, 5};
  EXPECT_EQ(genie::volume_draw_order(items, {0.0f, 32.0f, 0.0f}), expected);
  // So it is from the side, under perspective.
  EXPECT_EQ(genie::volume_draw_order(items, {0.0f, 32.0f, 0.0f, 1.5f}), expected);
}

// The next row's floor does not cut the feet of an object standing on the line
// between them, unless something there hides the object.
TEST(VolumeDrawOrder, TheFloorInFrontOfAnObjectIsDrawnBeforeIt) {
  const genie::volume_rows rows{0.0f, 32.0f, 0.0f};
  std::vector<genie::volume_item> items = {
      {false, false, {16.0f, 31.0f}, 0, false, 32.0f},
      {true, false, {16.0f, 16.0f}, 1, true, 32.0f},
      {true, false, {16.0f, 48.0f}, 1, true, 32.0f},
  };
  EXPECT_EQ(genie::volume_draw_order(items, rows), (std::vector<size_t>{1, 2, 0}));
  // A ramp continuing the one the object is on.
  items = {
      {false, false, {16.0f, 31.0f}, 0, false, 16.0f},
      {true, false, {16.0f, 16.0f}, 0, true, 0.0f, 0.0f, 32.0f},
      {true, false, {16.0f, 48.0f}, 0, true, 0.0f, 0.0f, 16.0f},
  };
  EXPECT_EQ(genie::volume_draw_order(items, rows), (std::vector<size_t>{1, 2, 0}));
  // The raised back of a ramp in front of an object on the ground.
  items = {
      {false, false, {16.0f, 31.0f}, 0, false, 0.0f},
      {true, false, {16.0f, 48.0f}, 0, true, 0.0f, 0.0f, 32.0f},
  };
  EXPECT_EQ(genie::volume_draw_order(items, rows), (std::vector<size_t>{0, 1}));
  // A parapet between the object and the floor in front of it.
  items = {
      {false, false, {16.0f, 31.0f}, 0, false, 32.0f},
      {true, false, {16.0f, 16.0f}, 1, true, 32.0f},
      {true, false, {16.0f, 48.0f}, 1, true, 32.0f},
      {true, false, {16.0f, 32.0f}, 1, false, 32.0f},
  };
  EXPECT_EQ(genie::volume_draw_order(items, rows), (std::vector<size_t>{1, 0, 3, 2}));
}

// Characters on one floor sort by depth although one is jumping.
TEST(VolumeDrawOrder, AJumpDoesNotReorderObjectsOfOneFloor) {
  const std::vector<genie::volume_item> items = {
      {false, false, {0.0f, 20.0f}, 0, false, 0.0f},
      {false, false, {4.0f, 10.0f}, 0, false, 40.0f},
  };
  EXPECT_EQ(genie::volume_draw_order(items, {0.0f, 32.0f, 0.0f}), (std::vector<size_t>{1, 0}));
}

namespace {

/// Where the line of sight from @p eye through ground point (@p x, @p y)
/// meets @p item: the distance along it, or nothing. Cells and levels are 10
/// units; a ramp rises along @p uphill.
std::optional<float> distance_on_sight(
    const genie::volume_item& item, genie::vec2 uphill, std::array<float, 3> eye, float x, float y) {
  const float dx = x - eye[0], dy = y - eye[1], dz = -eye[2];
  const genie::vec2 c = item.point;
  float t;
  if (item.top) {
    // z = low + slope * (distance uphill from the cell's middle + 5)
    const float s = item.rise / 10.0f;
    const float at_eye =
        item.z + item.rise * 0.5f + s * ((eye[0] - c.x) * uphill.x + (eye[1] - c.y) * uphill.y) - eye[2];
    t = at_eye / (dz - s * (dx * uphill.x + dy * uphill.y));
  } else {
    t = item.side ? (c.x - eye[0]) / dx : (c.y - eye[1]) / dy;
  }
  const genie::vec2 p{eye[0] + dx * t, eye[1] + dy * t};
  const float z = eye[2] + dz * t;
  bool on;
  if (item.top)
    on = std::abs(p.x - c.x) < 5.0f && std::abs(p.y - c.y) < 5.0f;
  else if (!item.wall)
    on = std::abs(p.x - c.x) < 3.0f && z > item.z && z < item.z + 20.0f;
  else
    on = std::abs(item.side ? p.y - c.y : p.x - c.x) < 5.0f && z > item.z && z < item.z + 10.0f;
  return on && t > 0.0f ? std::optional<float>{t} : std::nullopt;
}

} // namespace

// Random blocks with ramps between them, painted in the computed order and
// compared with the nearest surface on every line of sight of a raised eye.
TEST(VolumeDrawOrder, RandomBlocksAndRampsPaintLikeALineOfSight) {
  std::mt19937 rng(62);
  int ramps = 0;
  for (int round = 0; round < 40; ++round) {
    constexpr int kSide = 6;
    // Columns are centred on the eye's; index 0 and kSide + 1 stay empty.
    int height[kSide + 2][kSide + 2] = {};
    genie::vec2 rises[kSide + 2][kSide + 2] = {};
    bool ramp[kSide + 2][kSide + 2] = {};
    for (int r = 1; r <= kSide; ++r)
      for (int c = 1; c <= kSide; ++c)
        height[r][c] = static_cast<int>(rng() % 3);
    constexpr int kSteps[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    for (int r = 1; r <= kSide; ++r)
      for (int c = 1; c <= kSide; ++c) {
        const auto& step = kSteps[rng() % 4];
        if (height[r + step[0]][c + step[1]] == height[r][c] + 1 && !ramp[r + step[0]][c + step[1]]) {
          ramp[r][c] = true;
          rises[r][c] = {static_cast<float>(step[1]), static_cast<float>(step[0])};
          ++ramps;
        }
      }
    std::vector<std::pair<genie::volume_item, genie::vec2>> built;
    for (int r = 1; r <= kSide; ++r)
      for (int c = 1; c <= kSide; ++c) {
        const float x0 = static_cast<float>(c - 1 - kSide / 2) * 10.0f, y0 = static_cast<float>(r - 1) * 10.0f;
        const float z = static_cast<float>(height[r][c]) * 10.0f;
        if (ramp[r][c] || height[r][c] > 0)
          built.push_back({{true, false, {x0 + 5.0f, y0 + 5.0f}, height[r][c], true, z, 0.0f, ramp[r][c] ? 10.0f : 0.0f},
              rises[r][c]});
        for (int l = height[r + 1][c]; l < height[r][c]; ++l)
          built.push_back({{true, false, {x0 + 5.0f, y0 + 10.0f}, l, false, static_cast<float>(l) * 10.0f}, {}});
        // Only the sides turned to the eye's column are drawn.
        const bool left = x0 < 0.0f;
        for (int l = height[r][left ? c + 1 : c - 1]; l < height[r][c]; ++l)
          if (x0 != (left ? -10.0f : 0.0f))
            built.push_back(
                {{true, true, {left ? x0 + 10.0f : x0, y0 + 5.0f}, l, false, static_cast<float>(l) * 10.0f}, {}});
        // An object standing beside a ramp, on its outer side, is a limit of
        // the order; one on a ramp that rises toward the eye or across it
        // sinks into it.
        const bool beside = ramp[r][left ? c + 1 : c - 1];
        if (rng() % 3 == 0 && !beside && (!ramp[r][c] || rises[r][c].y < 0.0f))
          built.push_back({{false, false, {x0 + 5.0f, y0 + 5.0f}, 0, false, z + (ramp[r][c] ? 5.0f : 0.0f)}, {}});
      }
    std::shuffle(built.begin(), built.end(), rng);
    std::vector<genie::volume_item> items;
    for (const auto& b : built)
      items.push_back(b.first);
    genie::volume_rows rows{0.0f, 10.0f, 0.0f};
    rows.level_height = 10.0f;
    const auto order = genie::volume_draw_order(items, rows);
    ASSERT_EQ(std::set<size_t>(order.begin(), order.end()).size(), items.size());
    int wrong = 0;
    for (float y = -60.0f; y < 60.0f; y += 1.37f)
      for (float x = -50.0f; x < 50.0f; x += 1.13f) {
        float nearest = 1e9f, painted = 1e9f;
        for (const size_t i : order)
          if (const auto t = distance_on_sight(items[i], built[i].second, {0.0f, 150.0f, 160.0f}, x, y)) {
            painted = *t;
            nearest = std::min(nearest, *t);
          }
        wrong += painted > nearest + 1e-4f;
      }
    EXPECT_EQ(wrong, 0) << "round " << round;
  }
  EXPECT_GT(ramps, 100);
}

// -- Isometric draw order (spec/61_isometric_view/DESIGN.md section 3.4) ----

namespace {

constexpr float kCell = 10.0f;

/// The view-space point of lattice coordinates (u runs down-right on screen,
/// v down-left).
genie::vec2 lattice_point(float u, float v) {
  return {(u - v) * genie::view_2d::kDiagonal * kCell, (u + v) * genie::view_2d::kDiagonal * kCell};
}

genie::volume_rows lattice_rows() {
  genie::volume_rows rows;
  rows.lattice = genie::volume_lattice{{0.0f, 0.0f}, {kCell, kCell}, kCell};
  return rows;
}

enum class part { top, right, left };

/// A face of cell (u, v): its floor at @p level, or its near side facing
/// down-right or down-left from @p level up.
genie::volume_item lattice_face(part p, int u, int v, int level) {
  const float fu = static_cast<float>(u), fv = static_cast<float>(v);
  genie::volume_item item;
  item.wall = true;
  item.side = p == part::right;
  item.top = p == part::top;
  item.level = level;
  item.z = static_cast<float>(level) * kCell;
  item.point = p == part::top ? lattice_point(fu + 0.5f, fv + 0.5f)
      : p == part::right      ? lattice_point(fu + 1.0f, fv + 0.5f)
                              : lattice_point(fu + 0.5f, fv + 1.0f);
  return item;
}

genie::volume_item lattice_object(float u, float v, int level, float half_width) {
  genie::volume_item item;
  item.point = lattice_point(u, v);
  item.level = level;
  item.z = static_cast<float>(level) * kCell;
  item.half_width = half_width;
  return item;
}

/// What is drawn at screen (x, y) of @p item: the height of the point of it
/// there, or nothing. Of the points on one line of sight the highest is the
/// nearest. A ramp rises along @p uphill, a lattice direction.
std::optional<float> height_on_screen(const genie::volume_item& item, float x, float y, genie::vec2 uphill = {}) {
  constexpr float k = genie::view_2d::kDiagonal * kCell;
  if (!item.wall) {
    const float z = item.point.y * 0.5f - y;
    const bool on = std::abs(x - item.point.x) < item.half_width && z > item.z && z < item.z + 2.0f * kCell;
    return on ? std::optional<float>{z} : std::nullopt;
  }
  const genie::vec2 at{(item.point.x + item.point.y) / (2.0f * k), (item.point.y - item.point.x) / (2.0f * k)};
  if (item.top) {
    // z = low + rise * (cells uphill from the cell's middle + 1/2), where
    // u = (x + depth) / 2k, v = (depth - x) / 2k and depth = 2 (y + z).
    const float across = uphill.x * (x + 2.0f * y) + uphill.y * (2.0f * y - x);
    const float low = item.z + item.rise * (0.5f - uphill.x * at.x - uphill.y * at.y);
    const float z = (low + item.rise * across / (2.0f * k)) / (1.0f - item.rise * (uphill.x + uphill.y) / k);
    const float depth = 2.0f * (y + z);
    const float u = (x + depth) / (2.0f * k), v = (depth - x) / (2.0f * k);
    const bool on = std::abs(u - at.x) < 0.5f && std::abs(v - at.y) < 0.5f;
    return on ? std::optional<float>{z} : std::nullopt;
  }
  // On the wall's plane one coordinate is fixed; x gives the other.
  const float u = item.side ? at.x : at.y + x / k, v = item.side ? at.x - x / k : at.y;
  const float z = (u + v) * k * 0.5f - y;
  const bool on = std::abs(item.side ? v - at.y : u - at.x) < 0.5f && z > item.z && z < item.z + kCell;
  return on ? std::optional<float>{z} : std::nullopt;
}

/// The number of sample points where painting @p items in @p order does not
/// end with the nearest one.
int wrong_samples(const std::vector<genie::volume_item>& items, const std::vector<size_t>& order, float extent,
    const std::vector<genie::vec2>& uphill = {}) {
  int wrong = 0;
  for (float y = -4.0f * kCell; y < extent; y += 1.37f)
    for (float x = -extent; x < extent; x += 1.13f) {
      float nearest = -1e9f, painted = -1e9f;
      for (const size_t i : order)
        if (const auto z = height_on_screen(items[i], x, y, uphill.empty() ? genie::vec2{} : uphill[i])) {
          painted = *z;
          nearest = std::max(nearest, *z);
        }
      wrong += painted < nearest - 1e-2f;
    }
  return wrong;
}

} // namespace

TEST(IsometricDrawOrder, ABlockIsDrawnBottomUpWithItsFloorLast) {
  const std::vector<genie::volume_item> items{
      lattice_face(part::top, 0, 0, 2),
      lattice_face(part::left, 0, 0, 1),
      lattice_face(part::right, 0, 0, 0),
      lattice_face(part::left, 0, 0, 0),
  };
  const auto order = genie::volume_draw_order(items, lattice_rows());
  ASSERT_EQ(order.size(), 4u);
  EXPECT_EQ(order.back(), 0u);
  EXPECT_EQ(wrong_samples(items, order, 30.0f), 0);
}

TEST(IsometricDrawOrder, AnObjectBesideALongWallFollowsItsSideNotItsDepth) {
  // A wall along v = 1 from u = 0 to 7. The object in front of its far end is
  // farther away than the wall's near cells, the one behind its near end
  // nearer than the far cells.
  std::vector<genie::volume_item> items;
  for (int u = 0; u < 8; ++u)
    items.push_back(lattice_face(part::left, u, 0, 0));
  const size_t front = items.size();
  items.push_back(lattice_object(1.0f, 1.3f, 0, 4.0f));
  const size_t behind = items.size();
  items.push_back(lattice_object(6.5f, 0.6f, 0, 4.0f));
  const auto order = genie::volume_draw_order(items, lattice_rows());
  auto place = [&](size_t item) { return std::find(order.begin(), order.end(), item) - order.begin(); };
  EXPECT_GT(place(front), place(0));
  EXPECT_GT(place(front), place(1));
  EXPECT_LT(place(behind), place(6));
  EXPECT_LT(place(behind), place(7));
  EXPECT_EQ(wrong_samples(items, order, 90.0f), 0);
}

TEST(IsometricDrawOrder, AnObjectOnAnUpperFloorIsHiddenOnlyByWhatStandsBeforeIt) {
  const std::vector<genie::volume_item> items{
      lattice_object(0.5f, 0.5f, 1, 3.0f), // on the block's floor
      lattice_face(part::right, 0, 0, 0), // the block
      lattice_face(part::top, 0, 0, 1),
      lattice_face(part::left, 0, 0, 1), // a parapet on its near edge
  };
  const auto order = genie::volume_draw_order(items, lattice_rows());
  EXPECT_EQ(order, (std::vector<size_t>{1, 2, 0, 3}));
}

TEST(IsometricDrawOrder, ARampOnTheGroundCoversWhatIsBehindItButNotWhatStandsOnIt) {
  genie::volume_item ramp = lattice_face(part::top, 1, 1, 0);
  ramp.rise = kCell;
  genie::volume_item climber = lattice_object(1.5f, 1.5f, 0, 3.0f);
  climber.z = 0.5f * kCell;
  const std::vector<genie::volume_item> items{
      climber,
      ramp,
      lattice_face(part::left, 1, 0, 0),  // the walls behind the ramp
      lattice_face(part::right, 0, 1, 0),
      lattice_face(part::left, 1, 1, 0),  // one on its near side
      lattice_object(0.8f, 1.5f, 0, 3.0f), // behind the ramp, on the ground
  };
  const auto order = genie::volume_draw_order(items, lattice_rows());
  auto place = [&](size_t item) { return std::find(order.begin(), order.end(), item) - order.begin(); };
  EXPECT_LT(place(2), place(1));
  EXPECT_LT(place(3), place(1));
  EXPECT_LT(place(5), place(1));
  EXPECT_LT(place(1), place(0));
  EXPECT_LT(place(0), place(4));
}

TEST(IsometricDrawOrder, RandomBlocksAndObjectsPaintLikeALineOfSight) {
  std::mt19937 rng(60);
  for (int round = 0; round < 40; ++round) {
    constexpr int kSide = 6;
    int height[kSide + 1][kSide + 1] = {};
    for (int u = 0; u < kSide; ++u)
      for (int v = 0; v < kSide; ++v)
        height[u][v] = rng() % 2 ? static_cast<int>(rng() % 4) : 0;
    std::vector<genie::volume_item> items;
    for (int u = 0; u < kSide; ++u)
      for (int v = 0; v < kSide; ++v) {
        if (height[u][v] > 0)
          items.push_back(lattice_face(part::top, u, v, height[u][v]));
        for (int level = height[u + 1][v]; level < height[u][v]; ++level)
          items.push_back(lattice_face(part::right, u, v, level));
        for (int level = height[u][v + 1]; level < height[u][v]; ++level)
          items.push_back(lattice_face(part::left, u, v, level));
        if (rng() % 3 == 0)
          items.push_back(lattice_object(static_cast<float>(u) + 0.5f, static_cast<float>(v) + 0.5f, height[u][v], 3.0f));
      }
    std::shuffle(items.begin(), items.end(), rng);
    const auto order = genie::volume_draw_order(items, lattice_rows());
    ASSERT_EQ(order.size(), items.size());
    EXPECT_EQ(std::set<size_t>(order.begin(), order.end()).size(), items.size());
    EXPECT_EQ(wrong_samples(items, order, 90.0f), 0) << "round " << round;
  }
}

TEST(IsometricDrawOrder, RandomBlocksAndRampsPaintLikeALineOfSight) {
  std::mt19937 rng(62);
  int ramps = 0;
  for (int round = 0; round < 40; ++round) {
    constexpr int kSide = 6;
    // Index 0 and kSide + 1 stay empty.
    int height[kSide + 2][kSide + 2] = {};
    bool ramp[kSide + 2][kSide + 2] = {};
    for (int u = 1; u <= kSide; ++u)
      for (int v = 1; v <= kSide; ++v)
        height[u][v] = static_cast<int>(rng() % 3);
    std::vector<std::pair<genie::volume_item, genie::vec2>> built;
    constexpr int kSteps[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    for (int u = 1; u <= kSide; ++u)
      for (int v = 1; v <= kSide; ++v) {
        const auto& step = kSteps[rng() % 4];
        ramp[u][v] = height[u + step[0]][v + step[1]] == height[u][v] + 1 && !ramp[u + step[0]][v + step[1]];
        ramps += ramp[u][v];
        const genie::vec2 uphill{static_cast<float>(step[0]), static_cast<float>(step[1])};
        genie::volume_item top = lattice_face(part::top, u, v, height[u][v]);
        top.rise = ramp[u][v] ? kCell : 0.0f;
        if (ramp[u][v] || height[u][v] > 0)
          built.push_back({top, ramp[u][v] ? uphill : genie::vec2{}});
        for (int level = height[u + 1][v]; level < height[u][v]; ++level)
          built.push_back({lattice_face(part::right, u, v, level), {}});
        for (int level = height[u][v + 1]; level < height[u][v]; ++level)
          built.push_back({lattice_face(part::left, u, v, level), {}});
        // An object on a ramp that rises toward the viewer sinks into it, and
        // so does the corner of a wide card on any ramp.
        if (rng() % 3 == 0 && (!ramp[u][v] || uphill.x + uphill.y < 0.0f)) {
          genie::volume_item object = lattice_object(static_cast<float>(u) + 0.5f, static_cast<float>(v) + 0.5f,
              height[u][v], ramp[u][v] ? 0.25f : 3.0f);
          object.z += ramp[u][v] ? 0.5f * kCell : 0.0f;
          built.push_back({object, {}});
        }
      }
    std::shuffle(built.begin(), built.end(), rng);
    std::vector<genie::volume_item> items;
    std::vector<genie::vec2> uphill;
    for (const auto& b : built) {
      items.push_back(b.first);
      uphill.push_back(b.second);
    }
    const auto order = genie::volume_draw_order(items, lattice_rows());
    ASSERT_EQ(std::set<size_t>(order.begin(), order.end()).size(), items.size());
    EXPECT_EQ(wrong_samples(items, order, 100.0f, uphill), 0) << "round " << round;
  }
  EXPECT_GT(ramps, 100);
}

TEST(IsometricDrawOrder, AnUnresolvableCardStillGivesEveryItemOnce) {
  // A card far wider than the wall corner it stands in: in front of one side,
  // behind the other.
  const std::vector<genie::volume_item> items{
      lattice_face(part::left, 0, 2, 0),
      lattice_face(part::left, 1, 2, 0),
      lattice_face(part::right, 2, 0, 0),
      lattice_face(part::right, 2, 1, 0),
      lattice_object(2.4f, 2.6f, 0, 60.0f),
      lattice_object(3.4f, 0.2f, 0, 60.0f),
  };
  auto order = genie::volume_draw_order(items, lattice_rows());
  std::sort(order.begin(), order.end());
  EXPECT_EQ(order, (std::vector<size_t>{0, 1, 2, 3, 4, 5}));
}

// -- Faces a view can show (spec/55_side_view/DESIGN.md section 3.2) ---------

TEST(TilemapFaceViewTest, HiddenFacePlanesAreLeftOut) {
  using genie::face_bit;
  using genie::tile_face;
  genie::view_2d v;
  const genie::face_set block = face_bit(tile_face::block); // seen from everywhere
  const genie::face_set floor = face_bit(tile_face::floor), south = face_bit(tile_face::south),
                        west = face_bit(tile_face::west), east = face_bit(tile_face::east);
  EXPECT_EQ(genie::face_view_of(v).faces, block | floor | south | genie::kRampFaces);
  v.pitch = genie::view_pitch::side;
  EXPECT_EQ(genie::face_view_of(v).faces, block | south);
  EXPECT_FALSE(genie::face_view_of(v).cull_sides);
  v.perspective = 0.3f;
  EXPECT_EQ(genie::face_view_of(v).faces, block | floor | south | east | west | genie::kRampFaces);
  EXPECT_TRUE(genie::face_view_of(v).cull_sides);
  v.perspective = 0.0f;
  v.heading = genie::view_heading::east;
  EXPECT_EQ(genie::face_view_of(v).faces, block | west);
  v.pitch = genie::view_pitch::top;
  EXPECT_EQ(genie::face_view_of(v).faces, block | floor | west | genie::kRampFaces);
}

TEST(TilemapFaceViewTest, AnIsometricViewShowsTwoSides) {
  using genie::face_bit;
  using genie::tile_face;
  using genie::view_heading;
  const genie::face_set block = face_bit(tile_face::block);
  const genie::face_set ground = face_bit(tile_face::floor) | genie::kRampFaces;
  const genie::face_set north = face_bit(tile_face::north), south = face_bit(tile_face::south),
                        west = face_bit(tile_face::west), east = face_bit(tile_face::east);
  genie::view_2d v;
  v.pitch = genie::view_pitch::isometric;
  const std::pair<view_heading, genie::face_set> cases[] = {{view_heading::north, south | east},
      {view_heading::east, west | south}, {view_heading::south, north | west}, {view_heading::west, east | north}};
  for (const auto& [direction, sides] : cases) {
    v.heading = genie::heading_for(direction, v.pitch);
    EXPECT_EQ(genie::face_view_of(v).faces, block | ground | sides) << genie::view_heading_name(direction);
    EXPECT_FALSE(genie::face_view_of(v).cull_sides);
  }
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

  // A ramp comes before the objects standing on it.
  const auto item = genie::wall_volume_item(*map, {0, 0}, {genie::tile_face::ramp_east, 1}, genie::view_heading::north);
  EXPECT_TRUE(item.top);
  EXPECT_FLOAT_EQ(item.z, 16.0f);
  EXPECT_FLOAT_EQ(item.rise, 8.0f); // the lower half of the run
  const std::vector<genie::volume_item> items = {{false, false, {8.0f, 8.0f}, 0, false, 20.0f}, item};
  EXPECT_EQ(genie::volume_draw_order(items, genie::volume_rows_of(*map, genie::view_heading::north, {})),
      (std::vector<size_t>{1, 0}));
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
  EXPECT_EQ(one[0].image, tiles[0].image);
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
