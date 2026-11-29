// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::tile_coord;

namespace {

/// Tiles: 1 Full, 2 None, 3..6 RampLeft with heights [0.75,1] .. [0,0.25],
/// 7 RampRight [0,1].
std::shared_ptr<genie::tileset_asset> collision_set(genie::tile_orientation o = genie::tile_orientation::Orthogonal) {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.orientation = o;
  def.grid.tile_size = {16, 16};
  if (o == genie::tile_orientation::Hexagonal)
    def.grid.hex_side = 8;
  auto add = [&](int32_t id, const char* collision, std::vector<float> heights = {}) {
    genie::tile_def t;
    t.id = id;
    t.image = "t" + std::to_string(id);
    t.properties["collision"] = std::string{collision};
    if (!heights.empty())
      t.properties["ramp_heights"] = heights;
    def.tiles.push_back(t);
  };
  add(1, "Full");
  add(2, "None");
  add(3, "RampLeft", {0.75f, 1.0f});
  add(4, "RampLeft", {0.5f, 0.75f});
  add(5, "RampLeft", {0.25f, 0.5f});
  add(6, "RampLeft", {0.0f, 0.25f});
  add(7, "RampRight", {0.0f, 1.0f});
  def.next_tile_id = 8;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  return ts;
}

struct TilemapCollision : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
    map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    (*map)["cell_size"_key] = std::vector<float>{1.0f, 1.0f};
  }
  std::shared_ptr<genie::tilemap_component> map;
};

} // namespace

TEST_F(TilemapCollision, FullCellsMergeIntoRectangles) {
  auto ts = collision_set();
  // An L: a 3x2 block plus one cell below its left column, and a None tile.
  map->set_tiles({{0, 0}, {1, 0}, {2, 0}, {0, 1}, {1, 1}, {2, 1}, {0, 2}, {5, 5}}, {1, 1, 1, 1, 1, 1, 1, 2});
  auto polys = genie::tilemap_chunk_collision(*map, *ts, {0, 0});
  ASSERT_EQ(polys.size(), 2u);
  EXPECT_EQ(polys[0].size(), 4u);
  EXPECT_FLOAT_EQ(polys[0][1].x, 3.0f);  // 3 wide
  EXPECT_FLOAT_EQ(polys[0][2].y, 2.0f);  // 2 tall
  EXPECT_FLOAT_EQ(polys[1][2].y, 3.0f);
}

TEST_F(TilemapCollision, RampRunMerges) {
  auto ts = collision_set();
  map->set_tiles({{0, 0}, {1, 0}, {2, 0}, {3, 0}}, {3, 4, 5, 6});
  auto polys = genie::tilemap_chunk_collision(*map, *ts, {0, 0});
  ASSERT_EQ(polys.size(), 1u);
  // A triangle: bottom-left, top-left (height 1), bottom-right.
  ASSERT_EQ(polys[0].size(), 3u);
  EXPECT_FLOAT_EQ(polys[0][1].y, 0.0f);
  EXPECT_FLOAT_EQ(polys[0][2].x, 4.0f);
}

TEST_F(TilemapCollision, FortyFiveDegreeRampIsOneTriangle) {
  auto ts = collision_set();
  map->set_tiles({{0, 0}}, {7});
  auto polys = genie::tilemap_chunk_collision(*map, *ts, {0, 0});
  ASSERT_EQ(polys.size(), 1u);
  EXPECT_EQ(polys[0].size(), 3u);
}

TEST_F(TilemapCollision, DiscontinuousRampsStaySeparate) {
  auto ts = collision_set();
  map->set_tiles({{0, 0}, {1, 0}}, {7, 7});  // each rises 0 -> 1: a sawtooth
  EXPECT_EQ(genie::tilemap_chunk_collision(*map, *ts, {0, 0}).size(), 2u);
}

TEST_F(TilemapCollision, IsometricRowsBecomeParallelograms) {
  auto ts = collision_set(genie::tile_orientation::Isometric);
  map->set_tiles({{0, 0}, {1, 0}, {2, 0}, {0, 1}}, {1, 1, 1, 1});
  auto polys = genie::tilemap_chunk_collision(*map, *ts, {0, 0});
  ASSERT_EQ(polys.size(), 2u);
  EXPECT_EQ(polys[0].size(), 4u);
}

TEST_F(TilemapCollision, IsoRampTreatedAsFull) {
  auto ts = collision_set(genie::tile_orientation::Isometric);
  map->set_tiles({{0, 0}, {1, 0}}, {1, 7});
  auto polys = genie::tilemap_chunk_collision(*map, *ts, {0, 0});
  EXPECT_EQ(polys.size(), 1u);  // merged as one Full row
}

TEST_F(TilemapCollision, HexCellsAreHexagons) {
  auto ts = collision_set(genie::tile_orientation::Hexagonal);
  map->set_tiles({{0, 0}, {1, 0}}, {1, 1});
  auto polys = genie::tilemap_chunk_collision(*map, *ts, {0, 0});
  ASSERT_EQ(polys.size(), 2u);
  EXPECT_EQ(polys[0].size(), 6u);
}
