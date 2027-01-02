// MIT License © 2026 Binary Dice Games
/// @file test_building_tools.cpp
/// @brief What the editor does with buildings (spec/75_buildings/DESIGN.md
///        section 6).
#include "src/editor/building_tools.hpp"

#include "src/assets/tileset_asset.hpp"
#include "src/editor/block_tools.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>
#include <stb_image.h>

#include <filesystem>
#include <set>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace fs = std::filesystem;

using genie::tile_coord;

namespace {

/// Group 1, "house": 3 x 2 cells and 2 levels, two looks. Diamonds of 32 x 16.
std::shared_ptr<genie::tileset_asset> house_set() {
  genie::register_engine_classes();
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16.0f, 16.0f};
  def.grid.isometric_width = 32;
  genie::tile_group house;
  house.id = 1;
  house.name = "house";
  house.kind = genie::tile_group_kind::Building;
  house.box = {3, 2, 2};
  house.variants = {{1}, {2}};
  def.groups.push_back(house);
  for (const int32_t id : {1, 2}) {
    genie::tile_def tile;
    tile.id = id;
    tile.group = 1;
    def.tiles.push_back(tile);
  }
  def.next_group_id = 2;
  def.next_tile_id = 3;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  return ts;
}

std::shared_ptr<genie::tilemap_component> make_map(const std::shared_ptr<genie::tileset_asset>& ts) {
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map->use_assets(ts, nullptr);
  return map;
}

void fill(genie::tilemap_component& map, tile_coord at, std::array<int32_t, 3> size) {
  for (int32_t z = 0; z < size[2]; ++z)
    for (int32_t y = 0; y < size[1]; ++y)
      for (int32_t x = 0; x < size[0]; ++x)
        map.set_blocks({{at.x + x, at.y + y}}, z, {*genie::parse_block_shape("cube")});
}

genie::tile_brush brush(uint8_t turns = 0, int32_t variant = 0) {
  genie::tile_brush b{genie::tile_brush::kind_t::building, 1, variant};
  b.turns = turns;
  return b;
}

/// Alpha of pixel (x, y).
int alpha(const genie::building_guide& g, int32_t x, int32_t y) {
  return g.rgba[(static_cast<size_t>(y) * static_cast<size_t>(g.width) + static_cast<size_t>(x)) * 4 + 3];
}

} // namespace

TEST(BuildingToolsTest, TheBrushHoldsItsBuildingByTheMiddle) {
  const auto ts = house_set();
  const auto north = genie::brushed_building(*ts, brush(), {10, 10}, 1, 0);
  EXPECT_EQ(north.at, (tile_coord{9, 10}));
  EXPECT_EQ(north.level, 1);
  EXPECT_EQ(north.tile, 1);
  const auto west = genie::brushed_building(*ts, brush(1, 1), {10, 10}, 0, 0);
  EXPECT_EQ(west.at, (tile_coord{10, 9}));
  EXPECT_EQ(west.size, (std::array<int32_t, 3>{2, 3, 2}));
  EXPECT_EQ(west.tile, 2);
  // At random it picks both.
  std::set<int32_t> looks;
  for (int32_t x = 0; x < 32; ++x)
    looks.insert(genie::brushed_building(*ts, brush(0, -1), {x, 0}, 0, 7).tile);
  EXPECT_EQ(looks.size(), 2U);
}

TEST(BuildingToolsTest, ABlockOutIsABoxOfConnectedBlocks) {
  const auto ts = house_set();
  const auto map = make_map(ts);
  fill(*map, {0, 0}, {3, 2, 2});
  const auto box = genie::block_out_at(*map, {2, 1}, 1, 12);
  ASSERT_TRUE(box);
  EXPECT_EQ(box->at, (tile_coord{0, 0}));
  EXPECT_EQ(box->level, 0);
  EXPECT_EQ(box->size, (std::array<int32_t, 3>{3, 2, 2}));
  EXPECT_FALSE(genie::block_out_at(*map, {2, 1}, 1, 11)) << "more than asked for";
  EXPECT_FALSE(genie::block_out_at(*map, {5, 5}, 0, 12)) << "no block";
  map->set_blocks({{0, 0}}, 1, {});
  EXPECT_FALSE(genie::block_out_at(*map, {2, 1}, 1, 12)) << "a corner is missing";
}

TEST(BuildingToolsTest, ABuildingTurnsToFitItsBlockOut) {
  const auto ts = house_set();
  const auto map = make_map(ts);
  fill(*map, {0, 0}, {3, 2, 2});
  fill(*map, {10, 0}, {2, 3, 2});
  for (const uint8_t turns : {0, 1, 2, 3}) {
    const auto wide = genie::building_for_blocks(*map, *ts, brush(turns), {1, 1}, 0, 0);
    ASSERT_TRUE(wide);
    EXPECT_EQ(wide->at, (tile_coord{0, 0}));
    EXPECT_EQ(wide->turns, turns % 2 ? (turns + 1) % 4 : turns);
    const auto deep = genie::building_for_blocks(*map, *ts, brush(turns), {11, 2}, 1, 0);
    ASSERT_TRUE(deep);
    EXPECT_EQ(deep->turns, turns % 2 ? turns : turns + 1);
  }
  fill(*map, {3, 0}, {1, 1, 1});
  EXPECT_FALSE(genie::building_for_blocks(*map, *ts, brush(), {1, 1}, 0, 0));
}

TEST(BuildingToolsTest, AnAreaHoldsWholeBuildingsThatFit) {
  const auto ts = house_set();
  const auto map = make_map(ts);
  genie::apply_writes(*map, genie::building_writes(*map, genie::make_building(ts->definition().groups[0], {4, 1}, 0, 0)));
  const auto placed = genie::buildings_in_area(map->buildings(), *ts, brush(), {8, 4}, {0, 0}, 0, 0);
  std::vector<tile_coord> at;
  for (const auto& b : placed)
    at.push_back(b.at);
  // Nine columns by five rows hold three by two; one is in the way of two.
  EXPECT_EQ(at, (std::vector<tile_coord>{{0, 0}, {0, 2}}));
}

// ── Guides ───────────────────────────────────────────────────────────────────

TEST(BuildingToolsTest, TheGuidesAreTheBoxAtArtScale) {
  const auto ts = house_set();
  const genie::tile_group& house = ts->definition().groups[0];
  const auto top = genie::building_guides(house, ts->definition().grid, genie::view_pitch::top);
  ASSERT_EQ(top.size(), 4U);
  const std::vector<std::pair<std::string, int32_t>> wide = {{"down", 48}, {"left", 32}, {"up", 48}, {"right", 32}};
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(top[i].direction, wide[i].first);
    EXPECT_EQ(top[i].width, wide[i].second);
    EXPECT_EQ(top[i].height, (i % 2 ? 48 : 32) + 32);
    EXPECT_EQ(top[i].pivot, (std::array<int32_t, 2>{wide[i].second / 2, top[i].height}));
  }
  EXPECT_EQ(alpha(top[0], 0, 0), 255);
  EXPECT_EQ(alpha(top[0], 24, 32), 255) << "the near edge of the roof";
  EXPECT_EQ(alpha(top[0], 24, 48), 96) << "between its levels";
  EXPECT_EQ(alpha(top[0], 24, 40), 0);

  // Isometric: diamonds of 32 x 16 and levels of 16 * sqrt 2.
  const auto iso = genie::building_guides(house, ts->definition().grid, genie::view_pitch::isometric);
  ASSERT_EQ(iso.size(), 4U);
  EXPECT_EQ(iso[0].direction, "down-left");
  EXPECT_EQ(iso[1].direction, "up-left");
  EXPECT_EQ(iso[0].width, 5 * 16);
  EXPECT_EQ(iso[0].height, 5 * 8 + 46); // 45.25
  EXPECT_EQ(iso[0].pivot, (std::array<int32_t, 2>{3 * 16, iso[0].height}));
  EXPECT_EQ(iso[1].pivot[0], 2 * 16);
  EXPECT_EQ(alpha(iso[0], 0, 0), 0);

  EXPECT_TRUE(genie::building_guides(house, ts->definition().grid, genie::view_pitch::side).empty());
  EXPECT_TRUE(genie::building_guides(house, {{16.0f, 16.0f}, 0}, genie::view_pitch::isometric).empty());
}

TEST(BuildingToolsTest, GuidesAreWrittenAsPictures) {
  const auto ts = house_set();
  const fs::path dir = fs::temp_directory_path() / "genie_building_guides";
  fs::remove_all(dir);
  EXPECT_TRUE(genie::export_building_guides(dir, ts->definition(), "barn").empty());
  const auto files = genie::export_building_guides(dir, ts->definition());
  ASSERT_EQ(files.size(), 8U);
  int w = 0, h = 0, channels = 0;
  ASSERT_TRUE(stbi_info((dir / "buildings/house-down-left.png").string().c_str(), &w, &h, &channels));
  EXPECT_EQ(w, 80);
  EXPECT_EQ(h, 86);
  fs::remove_all(dir);
}
