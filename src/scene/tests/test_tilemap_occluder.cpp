// MIT License © 2026 Binary Dice Games
// Tile light occluders (spec/50_light_occlusion/DESIGN.md section 3.2).
#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace oc = bdg::genie::occlusion;

namespace {

/// Tiles: 1 Full occluder, 2 no occluder, 3 Collision occluder with Full
/// collision, 4 Collision occluder with a RampRight collision, 5 Full occluder
/// without collision, 6 Collision occluder without collision.
std::shared_ptr<genie::tileset_asset> occluder_set() {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  auto add = [&](int32_t id, const char* occluder, const char* collision) {
    genie::tile_def t;
    t.id = id;
    t.image = "t" + std::to_string(id);
    t.properties["occluder"] = std::string{occluder};
    t.properties["collision"] = std::string{collision};
    def.tiles.push_back(t);
  };
  add(1, "Full", "None");
  add(2, "None", "Full");
  add(3, "Collision", "Full");
  add(4, "Collision", "RampRight");
  add(5, "Full", "Full");
  add(6, "Collision", "None");
  def.next_tile_id = 7;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  return ts;
}

struct TilemapOccluder : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
    map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    (*map)["cell_size"_key] = std::vector<float>{1.0f, 1.0f};
  }
  std::shared_ptr<genie::tilemap_component> map;
};

size_t total_points(const std::vector<genie::collision_polygon>& loops) {
  size_t n = 0;
  for (const auto& l : loops)
    n += l.size();
  return n;
}

} // namespace

TEST_F(TilemapOccluder, TilePropertyDefaultsToNoneAndParses) {
  auto ts = occluder_set();
  EXPECT_EQ(ts->occluder(1), genie::tile_occluder::Full);
  EXPECT_EQ(ts->occluder(2), genie::tile_occluder::None);
  EXPECT_EQ(ts->occluder(3), genie::tile_occluder::Collision);
  EXPECT_EQ(ts->occluder(99), genie::tile_occluder::None);
  EXPECT_EQ(genie::parse_tile_occluder("garbage"), genie::tile_occluder::None);
}

TEST_F(TilemapOccluder, AWallRowIsOneFourEdgeLoop) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {1, 0}, {2, 0}, {3, 0}, {4, 0}}, {1, 1, 1, 1, 1});
  auto o = genie::tilemap_chunk_occluders(*map, *ts, {0, 0});
  ASSERT_EQ(o.loops.size(), 1u);
  EXPECT_EQ(o.loops[0].size(), 4u);
  EXPECT_TRUE(o.shapes.empty());
  float max_x = 0;
  for (auto p : o.loops[0])
    max_x = std::max(max_x, p.x);
  EXPECT_FLOAT_EQ(max_x, 5.0f);
}

TEST_F(TilemapOccluder, AnLShapeHasSixCorners) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {1, 0}, {2, 0}, {0, 1}, {0, 2}}, {1, 1, 1, 1, 1});
  auto o = genie::tilemap_chunk_occluders(*map, *ts, {0, 0});
  ASSERT_EQ(o.loops.size(), 1u);
  EXPECT_EQ(o.loops[0].size(), 6u);
}

TEST_F(TilemapOccluder, ARingHasAClockwiseOuterAndACounterClockwiseHoleLoop) {
  auto ts = occluder_set();
  std::vector<genie::tile_coord> cells;
  for (int x = 0; x < 3; ++x)
    for (int y = 0; y < 3; ++y)
      if (x != 1 || y != 1)
        cells.push_back({x, y});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  auto o = genie::tilemap_chunk_occluders(*map, *ts, {0, 0});
  ASSERT_EQ(o.loops.size(), 2u);
  const float a0 = oc::shoelace(o.loops[0]);
  const float a1 = oc::shoelace(o.loops[1]);
  EXPECT_LT(a0 * a1, 0.0f); // opposite windings
  EXPECT_EQ(total_points(o.loops), 8u);
}

TEST_F(TilemapOccluder, SeparateBlobsAreSeparateLoops) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {5, 5}}, {1, 1});
  EXPECT_EQ(genie::tilemap_chunk_occluders(*map, *ts, {0, 0}).loops.size(), 2u);
}

TEST_F(TilemapOccluder, NoOccluderTilesYieldNothing) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {1, 0}}, {2, 2}); // Full collision, no occluder
  auto o = genie::tilemap_chunk_occluders(*map, *ts, {0, 0});
  EXPECT_TRUE(o.loops.empty());
  EXPECT_TRUE(o.shapes.empty());
}

TEST_F(TilemapOccluder, CollisionTilesFollowTheirCollisionShapes) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {3, 0}, {6, 0}}, {3, 4, 6});
  auto o = genie::tilemap_chunk_occluders(*map, *ts, {0, 0});
  ASSERT_EQ(o.shapes.size(), 2u); // the Full box and the ramp triangle; tile 6 has no collision
  EXPECT_EQ(o.shapes[0].size(), 4u);
  EXPECT_EQ(o.shapes[1].size(), 3u);
  EXPECT_TRUE(o.loops.empty());
}

TEST_F(TilemapOccluder, FieldsDefault) {
  EXPECT_TRUE(map->occludes());
  EXPECT_EQ(map->occluder_light_mask(), 1u);
}

// ── Through the layer ───────────────────────────────────────────────────────

namespace {

struct Gathered {
  std::shared_ptr<genie::layer> lyr;
  std::shared_ptr<genie::object> obj;
};

Gathered layer_with(const std::shared_ptr<genie::tilemap_component>& map, const std::shared_ptr<genie::tileset_asset>& ts,
    genie::vec2 pos = {0, 0}) {
  Gathered g;
  g.lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  g.obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  (*pose)["position"_key] = std::vector<float>{pos.x, pos.y};
  g.obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  map->use_assets(ts, nullptr);
  g.obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  g.lyr->add_object("map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(g.obj)});
  return g;
}

const genie::rect kAll{{-1e4f, -1e4f}, {1e4f, 1e4f}};

} // namespace

TEST_F(TilemapOccluder, GatherTransformsLoopsToWorldAndHonoursTheMask) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {1, 0}}, {1, 1});
  (*map)["light_mask"_key] = int32_t{4};
  auto g = layer_with(map, ts, {100, 50});
  std::vector<oc::edge> edges;
  genie::gather_occluder_edges(*g.lyr, kAll, edges);
  ASSERT_EQ(edges.size(), 4u);
  EXPECT_EQ(edges[0].mask, 4u);
  float min_x = 1e9f, max_x = -1e9f;
  for (auto& e : edges) {
    min_x = std::min(min_x, e.a.x);
    max_x = std::max(max_x, e.a.x);
  }
  EXPECT_FLOAT_EQ(min_x, 100.0f);
  EXPECT_FLOAT_EQ(max_x, 102.0f);
}

TEST_F(TilemapOccluder, AMovingMapMovesItsEdgesAndChangesTheRowCacheKey) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {1, 0}}, {1, 1});
  auto g = layer_with(map, ts, {0, 0});
  std::vector<oc::edge> before, after;
  genie::gather_occluder_edges(*g.lyr, kAll, before);
  auto* pose = dynamic_cast<genie::pose_component*>(g.obj->find_component("PoseComponent"_key));
  (*pose)["position"_key] = std::vector<float>{40.0f, 0.0f};
  genie::gather_occluder_edges(*g.lyr, kAll, after);
  ASSERT_EQ(before.size(), after.size());
  EXPECT_FLOAT_EQ(after[0].a.x - before[0].a.x, 40.0f);
  EXPECT_NE(genie::hash_edges(before), genie::hash_edges(after));
}

TEST_F(TilemapOccluder, GatherSkipsAMapWithOcclusionOffOrOutOfReach) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}}, {1});
  auto g = layer_with(map, ts);
  std::vector<oc::edge> edges;
  genie::gather_occluder_edges(*g.lyr, {{500, 500}, {600, 600}}, edges);
  EXPECT_TRUE(edges.empty());
  (*map)["occlusion"_key] = false;
  genie::gather_occluder_edges(*g.lyr, kAll, edges);
  EXPECT_TRUE(edges.empty());
}

TEST_F(TilemapOccluder, TileEditsRebuildTheCachedChunk) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}}, {1});
  auto g = layer_with(map, ts);
  std::vector<oc::edge> a, b;
  genie::gather_occluder_edges(*g.lyr, kAll, a);
  ASSERT_EQ(a.size(), 4u);
  map->set_tiles({{1, 0}}, {1});
  genie::gather_occluder_edges(*g.lyr, kAll, b);
  EXPECT_EQ(b.size(), 4u); // still one merged rectangle
  EXPECT_NE(genie::hash_edges(a), genie::hash_edges(b));
  map->set_tiles({{0, 0}, {1, 0}}, {2, 2});
  std::vector<oc::edge> c;
  genie::gather_occluder_edges(*g.lyr, kAll, c);
  EXPECT_TRUE(c.empty());
}

// A light or an eye is blocked by what stands on its own storey only
// (spec/54_tilemap_levels DESIGN 3.6).
TEST_F(TilemapOccluder, EachLevelHasItsOwnEdges) {
  (*map)["cell_size"_key] = std::vector<float>{16.0f, 16.0f};
  const genie::block_ref cube{*genie::parse_block_shape("cube"), 0, true, {}, 1};
  map->set_blocks({{0, 0}, {1, 0}, {2, 0}}, 0, cube);
  map->set_blocks({{2, 0}}, 1, cube);
  auto g = layer_with(map, nullptr);
  const auto width = [&](int32_t level) {
    std::vector<oc::edge> edges;
    genie::gather_occluder_edges(*g.lyr, kAll, edges, 1, level);
    float lo = 1e9f, hi = -1e9f;
    for (const auto& e : edges) {
      lo = std::min({lo, e.a.x, e.b.x});
      hi = std::max({hi, e.a.x, e.b.x});
    }
    return edges.empty() ? 0.0f : hi - lo;
  };
  EXPECT_FLOAT_EQ(width(0), 48.0f);
  EXPECT_FLOAT_EQ(width(1), 16.0f);
  EXPECT_FLOAT_EQ(width(2), 0.0f);
  map->set_blocks({{1, 0}}, 1, cube); // the kept chunk of that level follows
  EXPECT_FLOAT_EQ(width(1), 32.0f);
  EXPECT_FLOAT_EQ(width(0), 48.0f);
}

TEST_F(TilemapOccluder, StoreyIsTheHighestFloorBelow) {
  (*map)["cell_size"_key] = std::vector<float>{16.0f, 16.0f};
  const genie::block_ref cube{*genie::parse_block_shape("cube"), 0, true, {}, 1};
  map->set_blocks({{0, 0}}, 0, cube);
  map->set_blocks({{0, 0}}, 3, cube); // hangs over it
  auto g = layer_with(map, nullptr);
  const auto under = [&](genie::vec2 at, float z) { return genie::storey_under(*g.lyr, at, z); };
  EXPECT_EQ(under({8, 8}, 16.0f).level, 1);
  EXPECT_FLOAT_EQ(under({8, 8}, 16.0f).height, 16.0f);
  EXPECT_EQ(under({8, 8}, 40.0f).level, 1) << "a lamp held up on the platform";
  EXPECT_EQ(under({8, 8}, 64.0f).level, 4);
  EXPECT_EQ(under({40, 8}, 40.0f).level, 0) << "beside it there is only the ground";
  EXPECT_EQ(under({8, 8}, 0.0f).level, 0);
}

TEST_F(TilemapOccluder, LightInsideTheRingsHoleStillSeesTheRing) {
  auto ts = occluder_set();
  std::vector<genie::tile_coord> cells;
  for (int x = 0; x < 3; ++x)
    for (int y = 0; y < 3; ++y)
      if (x != 1 || y != 1)
        cells.push_back({x, y});
  (*map)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  auto g = layer_with(map, ts);
  std::vector<oc::edge> edges;
  genie::gather_occluder_edges(*g.lyr, kAll, edges);
  EXPECT_TRUE(oc::polygons_containing(edges, {15, 15}, 1.0f).empty()); // in the hole
  EXPECT_EQ(oc::polygons_containing(edges, {5, 15}, 1.0f).size(), 1u); // inside the ring's wall
  const auto row = oc::build_point_row(edges, {15, 15}, 1, 1.0f, 512);
  float nearest = oc::kNoHit;
  for (const auto& t : row)
    nearest = std::min(nearest, t.enter);
  EXPECT_NEAR(nearest, 5.0f, 0.2f); // the hole's wall, 5 away
}

TEST_F(TilemapOccluder, WallFacesAddOpenSegments) {
  auto ts = occluder_set();
  map->set_tiles({{0, 0}, {1, 0}, {3, 0}}, {1, 1, 2}, std::nullopt, {genie::tile_face::south, 0});
  map->set_tiles({{2, 0}, {2, 1}}, {1, 1}, std::nullopt, {genie::tile_face::west, 0});
  auto o = genie::tilemap_chunk_occluders(*map, *ts, {0, 0});
  EXPECT_TRUE(o.loops.empty());
  ASSERT_EQ(o.walls.size(), 2u); // one X run (tile 2 does not occlude), one Y run
  EXPECT_FLOAT_EQ(o.walls[0][1].x, 2.0f);
  EXPECT_FLOAT_EQ(o.walls[0][1].y, 1.0f);
  EXPECT_FLOAT_EQ(o.walls[1][0].x, 2.0f);
  EXPECT_FLOAT_EQ(o.walls[1][1].y, 2.0f);
}

// -- Side view (spec/55_side_view/DESIGN.md section 3.6) ---------------------

TEST_F(TilemapOccluder, SideViewGathersOnlyTheFacingFacesOfOneDepthRow) {
  auto ts = occluder_set();
  // Depth row 0: a south face one level up. Depth row 3: another, elsewhere.
  map->set_tiles({{2, 0}}, {1}, std::nullopt, {genie::tile_face::south, 1});
  map->set_tiles({{7, 3}}, {1}, std::nullopt, {genie::tile_face::south, 0});
  auto g = layer_with(map, ts);
  std::vector<oc::edge> edges;
  genie::gather_slice_occluder_edges(*g.lyr, 0, 1.0f, {0, 10}, kAll, edges);
  ASSERT_EQ(edges.size(), 4u);
  for (const oc::edge& e : edges) {
    EXPECT_GE(e.a.x, 2.0f);
    EXPECT_LE(e.a.x, 3.0f);
    // Level 1 spans heights 1 to 2, drawn upward from the offset.
    EXPECT_GE(e.a.y, 8.0f);
    EXPECT_LE(e.a.y, 9.0f);
  }
  edges.clear();
  genie::gather_slice_occluder_edges(*g.lyr, 3, 1.0f, {0, 10}, kAll, edges);
  ASSERT_EQ(edges.size(), 4u);
  EXPECT_GE(edges[0].a.x, 7.0f);
}

TEST(SliceOccluderTest, BackdropLayersKeepPlanarCoordinatesFromTheSide) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  genie::view_2d base{{100.0f, 40.0f}, 1.0f, {200.0f, 200.0f}, {}, 0.3f};
  base.pitch = genie::view_pitch::side;
  base.lift = -64.0f; // the camera is 64 up
  base.level_height = 32.0f;
  EXPECT_EQ(genie::layer_view(base, *lyr).pitch, genie::view_pitch::side);
  (*lyr)["backdrop"_key] = true;
  const genie::view_2d back = genie::layer_view(base, *lyr);
  // Planar (100, -64) is the middle of the screen: screen up is negative y.
  EXPECT_FLOAT_EQ(back.to_screen({100.0f, -64.0f}).x, 100.0f);
  EXPECT_FLOAT_EQ(back.to_screen({100.0f, -64.0f}).y, 100.0f);
  EXPECT_FLOAT_EQ(back.to_screen({100.0f, -96.0f}).y, 68.0f);
}
