// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/baked/baked_atlas.hpp"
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

// ── "Sprite" collision: the tile image's atlas collider (spec/27 3.7) ──────

TEST_F(TilemapCollision, SpriteCollisionUsesTheImagesCollider) {
  auto atlas = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
  ASSERT_TRUE(atlas->apply(genie::baked::atlas_from_json(R"({"page_size": 64, "channels": {"albedo": 1},
      "images": [{"name": "rock", "page": 0, "x": 0, "y": 0, "w": 16, "h": 16,
                  "collider": {"shape": "box", "values": [4, 8, 8, 8]}},
                 {"name": "plain", "page": 0, "x": 16, "y": 0, "w": 16, "h": 16},
                 {"name": "ball", "page": 0, "x": 32, "y": 0, "w": 16, "h": 16,
                  "collider": {"shape": "circle", "values": [8, 8, 8]}}]})")));
  (*atlas)["state"_key] = "loaded"_key;
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  int32_t id = 1;
  for (const char* image : {"rock", "plain", "ball"}) {
    genie::tile_def t;
    t.id = id++;
    t.image = image;
    t.properties["collision"] = std::string{"Sprite"};
    def.tiles.push_back(t);
  }
  def.next_tile_id = id;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  map->use_assets(ts, atlas);
  map->set_tiles({{2, 0}, {3, 0}, {4, 0}, {6, 0}}, {1, 1, 2, 3});

  auto polys = genie::tilemap_chunk_collision(*map, *ts, {0, 0});
  // Two rock boxes (never merged), the plain tile's full cell, the ball's octagon.
  ASSERT_EQ(polys.size(), 4u);
  ASSERT_EQ(polys[0].size(), 4u);
  EXPECT_FLOAT_EQ(polys[0][0].x, 2.25f);
  EXPECT_FLOAT_EQ(polys[0][0].y, 0.5f);
  EXPECT_FLOAT_EQ(polys[0][2].x, 2.75f);
  EXPECT_FLOAT_EQ(polys[0][2].y, 1.0f);
  EXPECT_FLOAT_EQ(polys[1][0].x, 3.25f);
  EXPECT_EQ(polys[2].size(), 8u);
  EXPECT_NEAR(polys[2][0].x, 7.0f, 1e-5f); // centre (6.5, 0.5) + radius 0.5
  EXPECT_FLOAT_EQ(polys[3][1].x, 5.0f);    // the full cell [4, 5]
}

TEST(TileCollisionParse, SpriteIsAKind) {
  EXPECT_EQ(genie::parse_tile_collision("Sprite"), genie::tile_collision::Sprite);
}

// -- Wall strips (spec/53_view_directions/DESIGN.md section 3.7) -------------

TEST_F(TilemapCollision, WallRunsMergeIntoThinStrips) {
  auto ts = collision_set();
  (*map)["cell_size"_key] = std::vector<float>{16.0f, 16.0f};
  (*map)["volume"_key] = true;
  map->set_tiles({{0, 0}, {1, 0}, {3, 0}}, {1, 1, 1}, std::nullopt,
      {genie::tile_face::south, 0});
  map->set_tiles({{2, 0}, {2, 1}}, {1, 1}, std::nullopt, {genie::tile_face::west, 0});
  map->set_tiles({{5, 5}}, {1}, std::nullopt, {genie::tile_face::south, 1}); // upper level
  const auto strips = genie::tilemap_chunk_wall_collision(*map, *ts, {0, 0});
  ASSERT_EQ(strips.size(), 3u); // two X runs (a doorway at x = 2), one Y run
  const float w = map->cell_size(ts.get()).x, h = map->cell_size(ts.get()).y;
  EXPECT_FLOAT_EQ(strips[0][0].x, 0.0f);
  EXPECT_FLOAT_EQ(strips[0][0].y, h - 2.0f);
  EXPECT_FLOAT_EQ(strips[0][2].x, 2.0f * w);
  EXPECT_FLOAT_EQ(strips[0][2].y, h + 2.0f);
  EXPECT_FLOAT_EQ(strips[2][0].x, 2.0f * w - 2.0f);
  EXPECT_FLOAT_EQ(strips[2][2].y, 2.0f * h);
  (*map)["volume"_key] = false;
  EXPECT_TRUE(genie::tilemap_chunk_wall_collision(*map, *ts, {0, 0}).empty());
}

// -- Levels and ramp guards (spec/54_tilemap_levels/DESIGN.md section 3.4) ----

TEST_F(TilemapCollision, WallsAndFloorsAreReadPerLevel) {
  auto ts = collision_set();
  (*map)["volume"_key] = true;
  map->set_tiles({{5, 5}}, {1}, std::nullopt, {genie::tile_face::south, 1});
  map->set_tiles({{2, 2}}, {1}, std::nullopt, {genie::tile_face::floor, 1});
  EXPECT_TRUE(genie::tilemap_chunk_wall_collision(*map, *ts, {0, 0}).empty());
  EXPECT_EQ(genie::tilemap_chunk_wall_collision(*map, *ts, {0, 0}, 0.0f, 1).size(), 1u);
  EXPECT_TRUE(genie::tilemap_chunk_collision(*map, *ts, {0, 0}).empty());
  const auto floors = genie::tilemap_chunk_collision(*map, *ts, {0, 0}, {}, genie::face_ref{genie::tile_face::floor, 1});
  ASSERT_EQ(floors.size(), 1u);
  EXPECT_FLOAT_EQ(floors[0][0].x, 2.0f);
}

TEST_F(TilemapCollision, RampGuardsLineItsSidesAndLeaveItsEndsOpen) {
  auto ts = collision_set();
  (*map)["volume"_key] = true;
  // Two cells of a ramp rising east, and a second lane beside the first cell.
  map->set_tiles({{3, 2}, {4, 2}, {3, 3}}, {2, 2, 2}, std::nullopt, {genie::tile_face::ramp_east, 0});
  const auto guards = genie::tilemap_chunk_ramp_guards(*map, *ts, {0, 0}, 0);
  // (3,2): north side only (its south continues into the lane); (4,2): both
  // sides; (3,3): south side only. No guard across the rise (x lines).
  ASSERT_EQ(guards.size(), 4u);
  for (const auto& g : guards) {
    EXPECT_FLOAT_EQ(g[2].x - g[0].x, 1.0f); // one cell long along x
    const float line = 0.5f * (g[0].y + g[2].y);
    EXPECT_TRUE(line == 2.0f || line == 3.0f || line == 4.0f) << line;
  }
  EXPECT_TRUE(genie::tilemap_chunk_ramp_guards(*map, *ts, {0, 0}, 1).empty());
  const auto chunks = genie::tilemap_level_collision_chunks(*map);
  ASSERT_EQ(chunks.size(), 1u);
  const uint64_t before = genie::tilemap_level_collision_revision(*map, {0, 0});
  map->set_tiles({{20, 3}}, {2}, std::nullopt, {genie::tile_face::ramp_east, 0}); // the chunk east
  EXPECT_NE(genie::tilemap_level_collision_revision(*map, {0, 0}), before);
}
