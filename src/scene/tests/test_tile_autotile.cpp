// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <map>
#include <random>
#include <set>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::tile_coord;

namespace {

constexpr int32_t kTransitionBase = 1000;

/// @brief Adds full tiles for @p groups and every corner transition for
///        each pair in @p pairs (`kTransitionBase + pair * 64 + bits`).
genie::tileset_definition terrain_set(const std::vector<std::string>& names,
    const std::vector<std::pair<int32_t, int32_t>>& pairs) {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  const int n = genie::kTileVertices;
  for (size_t i = 0; i < names.size(); ++i) {
    genie::tile_group g;
    g.id = static_cast<int32_t>(i) + 1;
    g.name = names[i];
    def.groups.push_back(g);
    genie::tile_def t;
    t.id = g.id;
    t.image = names[i];
    t.group = g.id;
    t.corners.assign(static_cast<size_t>(n), g.id);
    def.tiles.push_back(t);
  }
  for (size_t p = 0; p < pairs.size(); ++p) {
    auto [a, b] = pairs[p];
    for (int bits = 1; bits < (1 << n) - 1; ++bits) {
      genie::tile_def t;
      t.id = kTransitionBase + static_cast<int32_t>(p) * 64 + bits;
      t.image = "edge-" + std::to_string(a) + "-" + std::to_string(b) + "-" + std::to_string(bits);
      for (int i = 0; i < n; ++i)
        t.corners.push_back((bits >> i) & 1 ? b : a);
      def.tiles.push_back(t);
    }
  }
  def.next_group_id = static_cast<int32_t>(names.size()) + 1;
  def.next_tile_id = kTransitionBase + 64 * static_cast<int32_t>(pairs.size() + 1);
  return def;
}

struct TileAutotile : public ::testing::Test {
  std::shared_ptr<genie::tileset_asset> ts;
  std::shared_ptr<genie::tilemap_component> map;

  void SetUp() override {
    genie::register_engine_classes();
    map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  }

  void use(const genie::tileset_definition& def) {
    ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    ts->set_definition(def);
  }

  void fill_area(int32_t w, int32_t h, int32_t id) {
    std::vector<tile_coord> cells;
    std::vector<int32_t> ids;
    for (int32_t y = 0; y < h; ++y)
      for (int32_t x = 0; x < w; ++x) {
        cells.push_back({x, y});
        ids.push_back(id);
      }
    map->set_tiles(cells, ids);
  }

  genie::paint_result paint(const std::vector<tile_coord>& cells, int32_t group, int32_t seed = 0) {
    auto r = genie::paint_terrain(*map, *ts, cells, group, seed);
    genie::apply_paint(*map, r);
    return r;
  }

  /// Every vertex shared by corner tiles in the area has one group.
  void expect_consistent(int32_t w, int32_t h) {
    auto grid = map->grid(ts.get());
    std::map<int64_t, int32_t> seen;
    for (int32_t y = 0; y < h; ++y)
      for (int32_t x = 0; x < w; ++x) {
        const genie::tile_def* t = ts->tile(map->get_tile({x, y}));
        ASSERT_NE(t, nullptr) << x << "," << y;
        auto v = grid.vertex_ids({x, y});
        ASSERT_EQ(t->corners.size(), v.size());
        for (int i = 0; i < genie::kTileVertices; ++i) {
          auto [it, inserted] = seen.emplace(v[static_cast<size_t>(i)], t->corners[static_cast<size_t>(i)]);
          EXPECT_EQ(it->second, t->corners[static_cast<size_t>(i)]) << "cell " << x << "," << y << " vertex " << i;
        }
      }
  }

  /// Distinct corner patterns present in the area.
  std::set<std::vector<int32_t>> patterns(int32_t w, int32_t h) {
    std::set<std::vector<int32_t>> out;
    for (int32_t y = 0; y < h; ++y)
      for (int32_t x = 0; x < w; ++x)
        if (const genie::tile_def* t = ts->tile(map->get_tile({x, y})))
          out.insert(t->corners);
    return out;
  }

  void random_painting(int32_t w, int32_t h, int32_t group, int strokes) {
    std::mt19937 rng(1234);
    for (int s = 0; s < strokes; ++s) {
      tile_coord c{static_cast<int32_t>(rng() % static_cast<uint32_t>(w - 2)) + 1,
          static_cast<int32_t>(rng() % static_cast<uint32_t>(h - 2)) + 1};
      paint({c}, s % 3 == 2 ? 1 : group);
    }
  }
};

} // namespace

// ── Terrain painting ─────────────────────────────────────────────────────────

TEST_F(TileAutotile, SingleCellGetsTransitionRing) {
  use(terrain_set({"grass", "water"}, {{1, 2}}));
  fill_area(5, 5, 1);
  auto r = paint({{2, 2}}, 2);
  EXPECT_TRUE(r.unresolved.empty());
  EXPECT_EQ(map->get_tile({2, 2}), 2);
  // TL neighbour has only its BR corner water (bit 4).
  EXPECT_EQ(map->get_tile({1, 1}), kTransitionBase + 4);
  // Right neighbour has TL and BL water (bits 1 + 8).
  EXPECT_EQ(map->get_tile({3, 2}), kTransitionBase + 9);
  EXPECT_EQ(map->get_tile({0, 0}), 1);
  expect_consistent(5, 5);
}

TEST_F(TileAutotile, AllSixteenSquarePatternsResolve) {
  use(terrain_set({"grass", "water"}, {{1, 2}}));
  fill_area(24, 24, 1);
  random_painting(24, 24, 2, 120);
  expect_consistent(24, 24);
  EXPECT_EQ(patterns(24, 24).size(), 16u);
}

TEST_F(TileAutotile, ChoiceIsDeterministicPerCell) {
  auto def = terrain_set({"grass"}, {});
  for (int32_t id : {2, 3}) {
    genie::tile_def t = def.tiles[0];
    t.id = id;
    t.image = "grass-" + std::to_string(id);
    def.tiles.push_back(t);
  }
  def.next_tile_id = 4;
  use(def);
  std::vector<tile_coord> area;
  for (int32_t y = 0; y < 20; ++y)
    for (int32_t x = 0; x < 20; ++x)
      area.push_back({x, y});
  paint(area, 1, 7);
  std::vector<int32_t> first;
  for (tile_coord c : area)
    first.push_back(map->get_tile(c));
  paint(area, 1, 7);
  for (size_t i = 0; i < area.size(); ++i)
    EXPECT_EQ(map->get_tile(area[i]), first[i]);
  EXPECT_GT(std::set<int32_t>(first.begin(), first.end()).size(), 1u);
  auto other = genie::paint_terrain(*map, *ts, area, 1, 8);
  EXPECT_FALSE(other.cells.empty());  // another seed re-rolls some cells
}

TEST_F(TileAutotile, WeightsAreRespected) {
  std::vector<genie::tile_candidate> cands{{1, 1.0f}, {2, 3.0f}};
  int ones = 0;
  constexpr int kN = 10000;
  for (int i = 0; i < kN; ++i)
    ones += genie::pick_weighted(cands, {i % 100, i / 100}, 3) == 1;
  EXPECT_NEAR(static_cast<double>(ones) / kN, 0.25, 0.03);
}

TEST_F(TileAutotile, ZeroWeightNeverChosen) {
  std::vector<genie::tile_candidate> cands{{1, 0.0f}, {2, 1.0f}};
  for (int i = 0; i < 1000; ++i)
    EXPECT_EQ(genie::pick_weighted(cands, {i, -i}, 0), 2);
  EXPECT_EQ(genie::pick_weighted({{1, 0.0f}}, {0, 0}, 0), 0);
}

TEST_F(TileAutotile, PropagationInsertsIntermediateGroup) {
  // forest(1) <-> field(2) <-> beach(3); no forest <-> beach tiles.
  use(terrain_set({"forest", "field", "beach"}, {{1, 2}, {2, 3}}));
  fill_area(11, 11, 3);
  auto r = paint({{5, 5}, {6, 5}}, 1);
  EXPECT_TRUE(r.unresolved.empty());
  expect_consistent(11, 11);
  bool saw_field = false;
  for (const auto& corners : patterns(11, 11)) {
    std::set<int32_t> groups(corners.begin(), corners.end());
    EXPECT_FALSE(groups.count(1) && groups.count(3)) << "forest touches beach";
    saw_field = saw_field || groups.count(2);
  }
  EXPECT_TRUE(saw_field);
  EXPECT_EQ(map->get_tile({0, 0}), 3);
}

TEST_F(TileAutotile, MissingTransitionIsReportedUnresolved) {
  use(terrain_set({"grass", "lava"}, {}));
  fill_area(5, 5, 1);
  auto r = paint({{2, 2}}, 2);
  EXPECT_FALSE(r.unresolved.empty());
  EXPECT_EQ(map->get_tile({2, 2}), 2);
}

TEST_F(TileAutotile, EmptyNeighboursStayEmpty) {
  use(terrain_set({"grass", "water"}, {{1, 2}}));
  paint({{0, 0}}, 2);
  EXPECT_EQ(map->get_tile({0, 0}), 2);
  EXPECT_EQ(map->get_tile({1, 0}), 0);
  EXPECT_EQ(map->get_tile({-1, -1}), 0);
}

TEST_F(TileAutotile, EraseClearsCellsAndKeepsNeighbours) {
  use(terrain_set({"grass", "water"}, {{1, 2}}));
  fill_area(5, 5, 1);
  paint({{2, 2}}, 2);
  int32_t neighbour = map->get_tile({3, 2});
  auto r = genie::erase_cells(*map, *ts, {{2, 2}}, true);
  genie::apply_paint(*map, r);
  EXPECT_EQ(map->get_tile({2, 2}), 0);
  EXPECT_EQ(map->get_tile({3, 2}), neighbour);
}

TEST_F(TileAutotile, FillStopsAtOtherGroups) {
  use(terrain_set({"grass", "water", "sand"}, {}));
  fill_area(6, 6, 1);
  // A wall of water at x = 3 splits the grass.
  map->set_tiles({{3, 0}, {3, 1}, {3, 2}, {3, 3}, {3, 4}, {3, 5}}, {2, 2, 2, 2, 2, 2});
  auto region = genie::fill_region(*map, *ts, {0, 0}, false);
  EXPECT_EQ(region.size(), 18u);
  for (tile_coord c : region)
    EXPECT_LT(c.x, 3);
}

TEST_F(TileAutotile, FillIsBounded) {
  use(terrain_set({"grass"}, {}));
  auto region = genie::fill_region(*map, *ts, {0, 0}, false);
  constexpr size_t kSide = 2 * genie::kTileChunkSize + 1;
  EXPECT_EQ(region.size(), kSide * kSide);
}

// ── Stamps ───────────────────────────────────────────────────────────────────

namespace {

/// grass(1) terrain plus a 2x2 "house"(2) stamp with two variants and a
/// 1x1 "well"(3) stamp.
genie::tileset_definition stamp_set() {
  auto def = terrain_set({"grass"}, {});
  genie::tile_group house;
  house.id = 2;
  house.name = "house";
  house.kind = genie::tile_group_kind::Stamp;
  house.size = {2, 2};
  house.anchor = {0, 1};
  genie::tile_group well;
  well.id = 3;
  well.name = "well";
  well.kind = genie::tile_group_kind::Stamp;
  int32_t id = 10;
  for (int v = 0; v < 2; ++v) {
    std::vector<int32_t> layout;
    for (int row = 0; row < 2; ++row)
      for (int col = 0; col < 2; ++col) {
        if (v == 1 && row == 0 && col == 1) {  // variant 1 has a transparent corner
          layout.push_back(0);
          continue;
        }
        genie::tile_def t;
        t.id = id++;
        t.image = "house" + std::to_string(v) + "@" + std::to_string(col) + "," + std::to_string(row);
        t.group = 2;
        t.stamp_cell = {col, row};
        def.tiles.push_back(t);
        layout.push_back(t.id);
      }
    house.variants.push_back(layout);
  }
  genie::tile_def w;
  w.id = id++;
  w.image = "well";
  w.group = 3;
  def.tiles.push_back(w);
  well.variants.push_back({w.id});
  def.groups.push_back(house);
  def.groups.push_back(well);
  def.next_group_id = 4;
  def.next_tile_id = id;
  return def;
}

} // namespace

TEST_F(TileAutotile, StampPlacedAtAnchor) {
  use(stamp_set());
  auto r = genie::place_stamp(*map, *ts, {5, 5}, 2, 0, 0);
  genie::apply_paint(*map, r);
  // Anchor (0, 1) at (5, 5): origin (5, 4).
  EXPECT_EQ(map->get_tile({5, 4}), 10);
  EXPECT_EQ(map->get_tile({6, 4}), 11);
  EXPECT_EQ(map->get_tile({5, 5}), 12);
  EXPECT_EQ(map->get_tile({6, 5}), 13);
}

TEST_F(TileAutotile, StampPiecesOnTopOfEachOtherStackInZ) {
  use(stamp_set());
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {5, 5}, 2, 0, 0));
  // The top row stands where the bottom row does: one cell down.
  EXPECT_EQ(genie::tile_stack_rows(*map, ts.get(), {5, 4}), 1);
  EXPECT_EQ(genie::tile_stack_rows(*map, ts.get(), {6, 4}), 1);
  EXPECT_EQ(genie::tile_stack_rows(*map, ts.get(), {5, 5}), 0);
  // A piece with nothing under it (here: erased) stands on its own cell, and
  // so does a tile that is not part of a stamp.
  map->set_tiles({{5, 5}}, {0});
  EXPECT_EQ(genie::tile_stack_rows(*map, ts.get(), {5, 4}), 0);
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {9, 9}, 3, 0, 0));
  EXPECT_EQ(genie::tile_stack_rows(*map, ts.get(), {9, 9}), 0);
}

TEST_F(TileAutotile, StampRegionPlacesOnlyThatPart) {
  use(stamp_set());
  // Right column {11, 13}; anchor = the region's bottom-left cell.
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {5, 5}, 2, 0, 0, {1, 0, 1, 2}));
  EXPECT_EQ(map->get_tile({5, 4}), 11);
  EXPECT_EQ(map->get_tile({5, 5}), 13);
  EXPECT_EQ(map->get_tile({4, 4}), 0);
  EXPECT_EQ(map->get_tile({6, 4}), 0);
}

TEST_F(TileAutotile, StampRegionIsClampedToTheStamp) {
  const genie::tile_group whole = stamp_set().groups[1];
  const genie::tile_group part = genie::crop_stamp(whole, {1, 1, 9, 9});
  EXPECT_EQ(part.size, (decltype(part.size){1, 1}));
  EXPECT_EQ(part.variants.front(), (std::vector<int32_t>{13}));
  EXPECT_EQ(genie::crop_stamp(whole, {5, 5, 1, 1}).size, whole.size);
  EXPECT_EQ(genie::crop_stamp(whole, {}).size, whole.size);
}

TEST_F(TileAutotile, StampZeroCellsKeepExistingTiles) {
  use(stamp_set());
  fill_area(10, 10, 1);
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {2, 3}, 2, 1, 0));
  EXPECT_EQ(map->get_tile({3, 2}), 1);  // variant 1's empty cell
  EXPECT_EQ(ts->tile(map->get_tile({2, 2}))->group, 2);
}

TEST_F(TileAutotile, StampVariantChoiceIsWeighted) {
  auto def = stamp_set();
  def.groups[1].variant_weights = {0.0f, 1.0f};
  use(def);
  for (int32_t i = 0; i < 50; ++i) {
    auto r = genie::place_stamp(*map, *ts, {i * 3, 0}, 2, -1, i);
    // Variant 1 never writes its empty cell, so three cells.
    EXPECT_EQ(r.cells.size(), 3u);
  }
}

TEST_F(TileAutotile, IntactStampIsDetected) {
  use(stamp_set());
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {5, 5}, 2, 0, 0));
  for (tile_coord c : {tile_coord{5, 4}, tile_coord{6, 5}}) {
    auto s = genie::find_intact_stamp(*map, *ts, c);
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->group, 2);
    EXPECT_EQ(s->variant, 0);
    EXPECT_EQ(s->origin, (tile_coord{5, 4}));
  }
  map->set_tiles({{6, 4}}, {1});
  EXPECT_FALSE(genie::find_intact_stamp(*map, *ts, {5, 5}).has_value());
}

TEST_F(TileAutotile, EraseRemovesWholeIntactStamp) {
  use(stamp_set());
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {5, 5}, 2, 0, 0));
  genie::apply_paint(*map, genie::erase_cells(*map, *ts, {{6, 4}}, true));
  for (tile_coord c : {tile_coord{5, 4}, tile_coord{6, 4}, tile_coord{5, 5}, tile_coord{6, 5}})
    EXPECT_EQ(map->get_tile(c), 0);
}

TEST_F(TileAutotile, EraseSinglePieceKeepsRest) {
  use(stamp_set());
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {5, 5}, 2, 0, 0));
  genie::apply_paint(*map, genie::erase_cells(*map, *ts, {{6, 4}}, false));
  EXPECT_EQ(map->get_tile({6, 4}), 0);
  EXPECT_EQ(map->get_tile({5, 4}), 10);
}

TEST_F(TileAutotile, TerrainFlowsAroundStamp) {
  auto def = stamp_set();
  auto extra = terrain_set({"grass", "water"}, {{1, 2}});
  // Add water(4) and grass<->water transitions to the stamp set.
  genie::tile_group water;
  water.id = 4;
  water.name = "water";
  def.groups.push_back(water);
  for (auto t : extra.tiles) {
    if (t.id == 1)
      continue;
    for (auto& c : t.corners)
      c = c == 2 ? 4 : c;
    if (t.group == 2)
      t.group = 4;
    t.id += 100;
    def.tiles.push_back(t);
  }
  def.next_group_id = 5;
  def.next_tile_id = 5000;
  use(def);
  fill_area(8, 8, 1);
  genie::apply_paint(*map, genie::place_stamp(*map, *ts, {3, 4}, 2, 0, 0));  // cells (3..4, 3..4)
  paint({{2, 3}}, 4);
  EXPECT_EQ(map->get_tile({3, 3}), 10);  // stamp pieces untouched
  EXPECT_EQ(map->get_tile({3, 4}), 12);
  EXPECT_TRUE(genie::find_intact_stamp(*map, *ts, {3, 3}).has_value());
}

// ── Block stamps (spec/62_glb_import/DESIGN.md section 5) ────────────────────

namespace {

/// Block stamp 1 of 2 x 3 cells, 2 levels tall (layout 5 x 5), every face
/// covered: the tile of layout cell (col, row) is `10 * row + col + 1`.
genie::tileset_definition block_set() {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  genie::tile_group g;
  g.id = 1;
  g.name = "chest";
  g.kind = genie::tile_group_kind::Stamp;
  g.size = {5, 5};
  g.block_depth = 3;
  g.anchor = {1, 2};
  g.variants.emplace_back();
  for (int row = 0; row < 5; ++row)
    for (int col = 0; col < 5; ++col) {
      if (row < 3 && col >= 2) {
        g.variants[0].push_back(0);
        continue;
      }
      genie::tile_def t;
      t.id = 10 * row + col + 1;
      t.image = "p" + std::to_string(t.id);
      t.group = 1;
      t.stamp_cell = {col, row};
      def.tiles.push_back(t);
      g.variants[0].push_back(t.id);
    }
  def.groups.push_back(g);
  def.next_group_id = 2;
  def.next_tile_id = 100;
  return def;
}

void write_all(genie::tilemap_component& map, const std::vector<genie::wall_write>& writes) {
  for (const auto& w : writes)
    map.set_tiles({w.cell}, {w.value}, std::nullopt, w.at);
}

} // namespace

TEST_F(TileAutotile, BlockStampCoversSouthEastAndTop) {
  use(block_set());
  using genie::tile_face;
  // Anchored at (1, 2): the block's north-west cell is (4, 4).
  for (const auto heading : {genie::view_heading::north, genie::view_heading::west}) {
    const auto writes = genie::place_wall_stamp(*ts, {5, 6}, heading, 1, -1, 0, {}, 1);
    EXPECT_EQ(writes.size(), 6u + 4u + 6u);
    std::map<int32_t, genie::wall_write> by_id;
    for (const auto& w : writes)
      by_id[w.value] = w;
    const auto expect = [&](int32_t id, tile_coord cell, tile_face face, int32_t level) {
      ASSERT_TRUE(by_id.count(id)) << id;
      EXPECT_EQ(by_id[id].cell.x, cell.x) << id;
      EXPECT_EQ(by_id[id].cell.y, cell.y) << id;
      EXPECT_EQ(by_id[id].at.face, face) << id;
      EXPECT_EQ(by_id[id].at.level, level) << id;
    };
    expect(1, {4, 4}, tile_face::floor, 3); // the top's north-west cell
    expect(22, {5, 6}, tile_face::floor, 3);
    expect(31, {4, 6}, tile_face::south, 2); // the south face's top row
    expect(42, {5, 6}, tile_face::south, 1);
    expect(33, {5, 6}, tile_face::east, 2); // the east face starts at the south
    expect(45, {5, 4}, tile_face::east, 1);
  }
}

TEST_F(TileAutotile, BlockStampRegionKeepsPiecesInPlace) {
  use(block_set());
  const auto writes = genie::place_wall_stamp(*ts, {5, 6}, genie::view_heading::north, 1, 0, 0, {2, 4, 1, 1});
  ASSERT_EQ(writes.size(), 1u);
  EXPECT_EQ(writes[0].value, 43);
  EXPECT_EQ(writes[0].cell, (tile_coord{5, 6}));
  EXPECT_EQ(writes[0].at.level, 0);
}

TEST_F(TileAutotile, WholeBlockIsFoundFromAnyPieceOrCellUnderIt) {
  use(block_set());
  const auto writes = genie::place_wall_stamp(*ts, {5, 6}, genie::view_heading::north, 1, 0, 0, {}, 1);
  write_all(*map, writes);
  for (const auto& w : writes)
    EXPECT_EQ(genie::find_block(*map, *ts, w.cell, w.at).size(), writes.size()) << w.value;
  EXPECT_EQ(genie::find_block_over(*map, *ts, {4, 5}, 1, 1).size(), writes.size());
  EXPECT_TRUE(genie::find_block_over(*map, *ts, {6, 5}, 1, 1).empty());
  EXPECT_TRUE(genie::find_block_over(*map, *ts, {4, 5}, 1, 0).empty());

  // Erasing one face takes the block along, each face once.
  const auto erased = genie::with_whole_blocks(*map, *ts, {{writes[0].cell, writes[0].at, 0},
                                                              {writes[1].cell, writes[1].at, 0}});
  EXPECT_EQ(erased.size(), writes.size());

  // Not whole any more: nothing but the face itself.
  map->set_tiles({writes[0].cell}, {0}, std::nullopt, writes[0].at);
  EXPECT_TRUE(genie::find_block(*map, *ts, writes[1].cell, writes[1].at).empty());
}

TEST_F(TileAutotile, BlockStampIsNotLaidOnTheFloor) {
  use(block_set());
  EXPECT_TRUE(genie::place_stamp(*map, *ts, {0, 0}, 1, 0, 0).cells.empty());
}

TEST_F(TileAutotile, OneByOneStampIsUniqueTile) {
  use(stamp_set());
  fill_area(4, 4, 1);
  auto r = genie::place_stamp(*map, *ts, {1, 1}, 3, -1, 0);
  ASSERT_EQ(r.cells.size(), 1u);
  genie::apply_paint(*map, r);
  EXPECT_EQ(map->get_tile({1, 1}), ts->group(3)->variants[0][0]);
  EXPECT_EQ(map->get_tile({0, 1}), 1);
}

