// MIT License © 2026 Binary Dice Games
/// @file test_tilemap_ao.cpp
/// @brief Tilemap ambient occlusion: the crease rule, its bands and their
///        cache (spec/60_tilemap_ambient_occlusion/DESIGN.md sections 3, 4).
#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_ao.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <cmath>
#include <optional>
#include <random>
#include <set>
#include <tuple>

using namespace bdg::bison;
namespace genie = bdg::genie;

using genie::ao_mask;
using genie::face_ref;
using genie::tile_coord;
using genie::tile_face;

namespace {

constexpr int32_t kPlain = 1;   ///< Auto, no light occluder.
constexpr int32_t kBlock = 2;   ///< Auto with a Full light occluder: raised on a floor.
constexpr int32_t kFull = 3;    ///< Full: raised on a floor.
constexpr int32_t kIgnored = 4; ///< None with a Full light occluder.

std::shared_ptr<genie::tileset_asset> make_tileset() {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  auto add = [&](int32_t id, const char* occluder, const char* ambient) {
    genie::tile_def t;
    t.id = id;
    t.image = "t" + std::to_string(id);
    t.properties["occluder"] = std::string{occluder};
    t.properties["ambient_occluder"] = std::string{ambient};
    def.tiles.push_back(t);
  };
  add(kPlain, "None", "Auto");
  add(kBlock, "Full", "Auto");
  add(kFull, "None", "Full");
  add(kIgnored, "Full", "None");
  def.next_tile_id = 5;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  return ts;
}

struct TilemapAo : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
    map = new_map();
    tileset = make_tileset();
  }

  static std::shared_ptr<genie::tilemap_component> new_map() {
    auto m = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    (*m)["cell_size"_key] = std::vector<float>{1.0f, 1.0f};
    return m;
  }

  void paint(tile_coord cell, face_ref at = {}, int32_t id = kPlain) { map->set_tiles({cell}, {id}, std::nullopt, at); }

  /// Floor over the cells -2..4.
  void paint_floor() {
    for (int32_t y = -2; y <= 4; ++y)
      for (int32_t x = -2; x <= 4; ++x)
        paint({x, y});
  }

  ao_mask mask(tile_coord cell, face_ref at = {}) const { return genie::tile_ao_mask(*map, *tileset, cell, at); }

  std::shared_ptr<genie::tilemap_component> map;
  std::shared_ptr<genie::tileset_asset> tileset;
};

/// Occlusion of @p mask at @p p of the face's unit square, as rasterized.
float occlusion_at(ao_mask mask, float radius, float strength, genie::vec2 p) {
  std::array<genie::ao_band, 8> bands;
  const size_t n = genie::ao_bands(mask, radius, strength, bands);
  float best = 0.0f; // bands only share borders, where they agree
  for (size_t b = 0; b < n; ++b)
    for (const auto& tri : {std::array<size_t, 3>{0, 1, 2}, std::array<size_t, 3>{0, 2, 3}}) {
      const genie::vec2 a = bands[b].at[tri[0]], u = bands[b].at[tri[1]] - a, v = bands[b].at[tri[2]] - a, q = p - a;
      const float det = u.x * v.y - u.y * v.x;
      const float s = (q.x * v.y - q.y * v.x) / det, t = (u.x * q.y - u.y * q.x) / det;
      if (s < -1e-4f || t < -1e-4f || s + t > 1.0001f)
        continue;
      best = std::max(best,
          bands[b].occlusion[tri[0]] * (1 - s - t) + bands[b].occlusion[tri[1]] * s + bands[b].occlusion[tri[2]] * t);
    }
  return best;
}

} // namespace

// ── Rule (DESIGN 3.1) ────────────────────────────────────────────────────────

TEST_F(TilemapAo, OpenFloorAndEmptyCellsHaveNoCreases) {
  paint_floor();
  EXPECT_EQ(mask({0, 0}), 0);
  EXPECT_EQ(mask({4, 4}), 0); // the map's border is no wall
  EXPECT_EQ(mask({9, 9}), 0);
}

TEST_F(TilemapAo, AFloorIsOccludedAlongTheWallsThatFaceIt) {
  paint_floor();
  paint({1, 0}, {tile_face::south, 0}); // north of (1, 1)
  EXPECT_EQ(mask({1, 1}), genie::kAoUp);
  EXPECT_EQ(mask({0, 1}), genie::kAoUpRight); // past the wall's end
  EXPECT_EQ(mask({2, 1}), genie::kAoUpLeft);
  EXPECT_EQ(mask({1, 0}), 0); // behind the one-sided wall

  paint({0, 1}, {tile_face::east, 0});
  EXPECT_EQ(mask({1, 1}), genie::kAoUp | genie::kAoLeft); // an inner corner
  paint({2, 1}, {tile_face::west, 0});
  paint({1, 2}, {tile_face::north, 0});
  EXPECT_EQ(mask({1, 1}), genie::kAoUp | genie::kAoLeft | genie::kAoRight | genie::kAoDown);
}

TEST_F(TilemapAo, AWallIsOccludedByFloorsAndTheWallsBesideIt) {
  const face_ref south{tile_face::south, 0};
  paint({1, 0}, south);
  EXPECT_EQ(mask({1, 0}, south), 0);
  paint({1, 1}); // the floor it stands on
  EXPECT_EQ(mask({1, 0}, south), genie::kAoDown);
  paint({1, 1}, {tile_face::floor, 1}); // an overhang above
  EXPECT_EQ(mask({1, 0}, south), genie::kAoDown | genie::kAoUp);
  // Seen from outside, a south face's right is east.
  paint({2, 1}, {tile_face::west, 0});
  EXPECT_EQ(mask({1, 0}, south), genie::kAoDown | genie::kAoUp | genie::kAoRight);
  paint({0, 1}, {tile_face::east, 0});
  EXPECT_EQ(mask({1, 0}, south), genie::kAoDown | genie::kAoUp | genie::kAoRight | genie::kAoLeft);
}

TEST_F(TilemapAo, EveryWallSideReadsLeftAndRightFromOutside) {
  // Each face with the wall on the right of someone looking at it.
  const std::tuple<tile_face, tile_coord, tile_coord, tile_face> cases[] = {
      {tile_face::south, {0, 0}, {1, 1}, tile_face::west},
      {tile_face::west, {0, 0}, {-1, 1}, tile_face::north},
      {tile_face::north, {0, 0}, {-1, -1}, tile_face::east},
      {tile_face::east, {0, 0}, {1, -1}, tile_face::south},
  };
  for (const auto& [face, cell, other, other_face] : cases) {
    map = new_map();
    paint(cell, {face, 0});
    paint(other, {other_face, 0});
    EXPECT_EQ(mask(cell, {face, 0}), genie::kAoRight) << genie::tile_face_name(face);
    EXPECT_EQ(mask(other, {other_face, 0}), genie::kAoLeft) << genie::tile_face_name(face);
  }
}

TEST_F(TilemapAo, LevelsAreSeparate) {
  paint({1, 1});
  paint({1, 1}, {tile_face::floor, 2});
  paint({1, 0}, {tile_face::south, 2});
  EXPECT_EQ(mask({1, 1}), 0);
  EXPECT_EQ(mask({1, 1}, {tile_face::floor, 2}), genie::kAoUp);
  EXPECT_EQ(mask({1, 0}, {tile_face::south, 2}), genie::kAoDown);
}

TEST_F(TilemapAo, RaisedFloorTilesOccludeAndReceiveNothing) {
  for (const int32_t raised : {kBlock, kFull}) {
    map = new_map();
    paint_floor();
    paint({1, 1}, {}, raised);
    EXPECT_EQ(mask({1, 2}), genie::kAoUp) << raised;
    EXPECT_EQ(mask({0, 1}), genie::kAoRight) << raised;
    EXPECT_EQ(mask({0, 0}), genie::kAoDownRight) << raised;
    paint({1, 2}, {}, raised);
    EXPECT_EQ(mask({1, 1}), 0) << raised;
  }
}

TEST_F(TilemapAo, TilesSetToNoneDoNotOcclude) {
  paint_floor();
  paint({1, 1}, {}, kIgnored);
  paint({3, 0}, {tile_face::south, 0}, kIgnored);
  EXPECT_EQ(mask({1, 2}), 0);
  EXPECT_EQ(mask({3, 1}), 0);
}

TEST_F(TilemapAo, MirroredCellsKeepTheirTile) {
  paint({1, 1});
  paint({1, 0}, {tile_face::south, 0}, kPlain | genie::kTileMirrored);
  EXPECT_EQ(mask({1, 1}), genie::kAoUp);
}

TEST_F(TilemapAo, RampsReceiveAlongTheirSidesOnly) {
  // Rising east, its right (going up) is south.
  paint({1, 1}, {tile_face::ramp_east, 0});
  for (const auto& [cell, face] : {std::pair{tile_coord{1, 0}, tile_face::south}, {tile_coord{1, 2}, tile_face::north},
           {tile_coord{2, 1}, tile_face::west}, {tile_coord{0, 1}, tile_face::east}})
    paint(cell, {face, 0});
  EXPECT_EQ(mask({1, 1}, {tile_face::ramp_east, 0}), genie::kAoLeft | genie::kAoRight);
  paint({1, 2}, {tile_face::north, 0}, 0);
  EXPECT_EQ(mask({1, 1}, {tile_face::ramp_east, 0}), genie::kAoLeft);
}

// ── Bands (DESIGN 3.4) ───────────────────────────────────────────────────────

TEST(TilemapAoBands, FadeFromTheEdgeToNothingAtTheRadius) {
  EXPECT_FLOAT_EQ(occlusion_at(genie::kAoUp, 0.4f, 0.5f, {0.5f, 0.0f}), 0.5f);
  EXPECT_NEAR(occlusion_at(genie::kAoUp, 0.4f, 0.5f, {0.5f, 0.2f}), 0.25f, 1e-5f);
  EXPECT_NEAR(occlusion_at(genie::kAoUp, 0.4f, 0.5f, {0.5f, 0.4f}), 0.0f, 1e-5f);
  EXPECT_FLOAT_EQ(occlusion_at(genie::kAoUp, 0.4f, 0.5f, {0.5f, 0.9f}), 0.0f);
  EXPECT_FLOAT_EQ(occlusion_at(genie::kAoLeft, 0.4f, 0.5f, {0.0f, 1.0f}), 0.5f);
  EXPECT_FLOAT_EQ(occlusion_at(genie::kAoDown | genie::kAoRight, 0.4f, 0.5f, {1.0f, 1.0f}), 0.75f);
  EXPECT_FLOAT_EQ(occlusion_at(genie::kAoDownLeft, 0.4f, 0.5f, {0.0f, 1.0f}), 0.5f);
}

TEST(TilemapAoBands, TheMostAreEightAndNoneOverlapOrLeaveTheFace) {
  std::array<genie::ao_band, 8> bands;
  for (int m = 0; m < 256; ++m)
    for (const float r : {0.05f, 0.35f, 0.5f}) {
      const size_t n = genie::ao_bands(static_cast<ao_mask>(m), r, 1.0f, bands);
      ASSERT_LE(n, 8u);
      // An outer corner next to an occluded edge is not a mask the rule gives.
      const auto on = [&](int bit) { return (m >> bit & 1) != 0; };
      bool valid = true;
      for (int i = 0; i < 4; ++i)
        valid = valid && !(on(4 + i) && (on(i) || on((i + 1) % 4)));
      float area = 0.0f;
      std::set<std::pair<int, int>> covered;
      for (size_t b = 0; b < n; ++b) {
        const auto& q = bands[b].at;
        for (const auto& p : q) {
          EXPECT_GE(std::min(p.x, p.y), 0.0f);
          EXPECT_LE(std::max(p.x, p.y), 1.0f);
        }
        const float w = std::abs(q[2].x - q[0].x), h = std::abs(q[2].y - q[0].y);
        EXPECT_GT(w * h, 0.0f);
        area += w * h;
        const float x0 = std::min(q[0].x, q[2].x), y0 = std::min(q[0].y, q[2].y);
        for (int y = 0; y < 40; ++y)
          for (int x = 0; x < 40; ++x)
            if (const float px = (x + 0.5f) / 40, py = (y + 0.5f) / 40;
                px > x0 && px < x0 + w && py > y0 && py < y0 + h && valid && r != 0.5f && !(on(0) && on(2)) &&
                !(on(1) && on(3)))
              EXPECT_TRUE(covered.insert({x, y}).second) << m << " " << r;
      }
      if (valid)
        EXPECT_LE(area, 1.0001f) << m << " " << r;
    }
}

TEST(TilemapAoBands, NothingWithoutStrength) {
  std::array<genie::ao_band, 8> bands;
  EXPECT_EQ(genie::ao_bands(0, 0.35f, 0.5f, bands), 0u);
  EXPECT_EQ(genie::ao_bands(0xF, 0.35f, 0.0f, bands), 0u);
}

// ── Continuity (DESIGN 3.4) ──────────────────────────────────────────────────

TEST_F(TilemapAo, ShadingIsContinuousAcrossCoplanarFaces) {
  // Random columns of blocks with every exposed side painted. (A block in the
  // air has an underside, which no face can hold: DESIGN 3.1.)
  constexpr int kN = 5, kH = 3;
  std::mt19937 rng{7};
  int compared = 0;
  for (int round = 0; round < 40; ++round) {
    map = new_map();
    int height[kN][kN];
    for (auto& row : height)
      for (int& h : row)
        h = static_cast<int>(rng() % 5) - 1; // -1 and 0: open floor
    auto is_solid = [&](int x, int y, int l) {
      return l < 0 || (x >= 0 && y >= 0 && x < kN && y < kN && l < height[y][x]);
    };
    const std::tuple<tile_face, int, int> sides[] = {
        {tile_face::south, 0, 1}, {tile_face::west, -1, 0}, {tile_face::north, 0, -1}, {tile_face::east, 1, 0}};
    std::set<std::tuple<int, int, int, int>> faces; // face, x, y, level
    auto add = [&](int x, int y, face_ref at) {
      paint({x, y}, at);
      faces.insert({static_cast<int>(at.face), x, y, at.level});
    };
    for (int l = 0; l <= kH; ++l)
      for (int y = -1; y <= kN; ++y)
        for (int x = -1; x <= kN; ++x) {
          if (!is_solid(x, y, l) && is_solid(x, y, l - 1))
            add(x, y, {tile_face::floor, l});
          for (const auto& [face, dx, dy] : sides)
            if (is_solid(x, y, l) && !is_solid(x + dx, y + dy, l))
              add(x, y, {face, l});
        }
    for (const auto& [f, x, y, l] : faces) {
      const auto face = static_cast<tile_face>(f);
      // The coplanar face past this one's right edge and past its bottom.
      std::tuple<int, int, int, int> right{f, x + 1, y, l}, down{f, x, y + 1, l};
      if (face != tile_face::floor) {
        down = {f, x, y, l - 1};
        right = face == tile_face::south ? std::tuple{f, x + 1, y, l}
            : face == tile_face::west    ? std::tuple{f, x, y + 1, l}
            : face == tile_face::north   ? std::tuple{f, x - 1, y, l}
                                         : std::tuple{f, x, y - 1, l};
      }
      const ao_mask here = mask({x, y}, {face, l});
      for (const bool to_right : {true, false}) {
        const auto& next = to_right ? right : down;
        if (!faces.count(next))
          continue;
        const auto& [nf, nx, ny, nl] = next;
        const ao_mask there = mask({nx, ny}, {face, nl});
        // A block standing between them is a crease, not a shared border.
        if ((here & (to_right ? genie::kAoRight : genie::kAoDown)) ||
            (there & (to_right ? genie::kAoLeft : genie::kAoUp)))
          continue;
        ++compared;
        for (int i = 0; i <= 20; ++i) {
          const float t = i / 20.0f;
          const float a = occlusion_at(here, 0.35f, 0.5f, to_right ? genie::vec2{1, t} : genie::vec2{t, 1});
          const float b = occlusion_at(there, 0.35f, 0.5f, to_right ? genie::vec2{0, t} : genie::vec2{t, 0});
          ASSERT_NEAR(a, b, 1e-3f) << genie::tile_face_name(face) << " " << x << "," << y << " level " << l;
        }
      }
    }
  }
  EXPECT_GT(compared, 1000);
}

// ── Cache (DESIGN section 4) ─────────────────────────────────────────────────

TEST_F(TilemapAo, TheCacheMatchesTheRuleAndRebuildsOnlyChangedNeighbourhoods) {
  for (int32_t x = -1; x < 64; ++x)
    paint({x, 0});
  genie::tilemap_ao_cache cache;
  auto check = [&] {
    cache.sync(*map, tileset.get());
    for (int32_t x = -1; x < 64; ++x)
      ASSERT_EQ(cache.mask({x, 0}, {}), mask({x, 0})) << x;
  };
  check();
  EXPECT_EQ(cache.rebuilt_chunks(), 5u);
  EXPECT_GE(cache.memory_bytes(), 5u * genie::kTileChunkCells);
  check();
  EXPECT_EQ(cache.rebuilt_chunks(), 5u); // nothing changed

  // A wall in chunk 1 touching chunk 0: chunks 0, 1 and 2 look at it.
  paint({16, 0}, {tile_face::west, 0});
  check();
  EXPECT_EQ(cache.mask({15, 0}, {}), genie::kAoRight);
  EXPECT_EQ(cache.rebuilt_chunks(), 8u);

  // Another tile property recomputes everything.
  tileset->set_property(false, kPlain, "ambient_occluder", genie::tile_property_value{std::string{"None"}});
  check();
  EXPECT_EQ(cache.mask({15, 0}, {}), 0);
  EXPECT_EQ(cache.rebuilt_chunks(), 13u);

  // Chunks erased from the map leave the cache.
  const uint64_t bytes = cache.memory_bytes();
  for (int32_t x = 48; x < 64; ++x)
    paint({x, 0}, {}, 0);
  cache.sync(*map, tileset.get());
  EXPECT_LT(cache.memory_bytes(), bytes);
}

TEST_F(TilemapAo, TheCacheFollowsThePage) {
  paint_floor();
  map->add_page("other");
  map->set_tiles({{1, 1}, {1, 2}}, {kPlain, kBlock}, std::string{"other"});
  genie::tilemap_ao_cache cache;
  cache.sync(*map, tileset.get());
  EXPECT_EQ(cache.mask({1, 1}, {}), 0);
  map->set_page("other");
  cache.sync(*map, tileset.get());
  EXPECT_EQ(cache.mask({1, 1}, {}), genie::kAoDown);
}

TEST_F(TilemapAo, OnlyAMapThatDrawsItKeepsACache) {
  paint_floor();
  EXPECT_EQ(genie::prepare_tilemap_ao(*map, tileset.get(), true), nullptr);
  EXPECT_EQ(map->ao_cache(), nullptr);
  (*map)["ambient_occlusion"_key] = true;
  ASSERT_NE(genie::prepare_tilemap_ao(*map, tileset.get(), true), nullptr);
  EXPECT_NE(map->ao_cache(), nullptr);
  EXPECT_EQ(genie::prepare_tilemap_ao(*map, tileset.get(), false), nullptr); // the config
  EXPECT_EQ(map->ao_cache(), nullptr);
  ASSERT_NE(genie::prepare_tilemap_ao(*map, tileset.get(), true), nullptr);
  (*map)["ambient_occlusion"_key] = false;
  EXPECT_EQ(genie::prepare_tilemap_ao(*map, tileset.get(), true), nullptr);
  EXPECT_EQ(map->ao_cache(), nullptr);

  auto sprite = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  (*sprite)["ambient_occlusion"_key] = true;
  EXPECT_EQ(genie::prepare_tilemap_ao(*sprite, tileset.get(), true), nullptr);
}

// ── Around shapes that do not fill their cell (DESIGN 3.4) ───────────────────

namespace {

/// What a floor cell loses at @p p of its unit square: its creases and the
/// rings, which blend where those of two blocks overlap.
float floor_occlusion(
    const genie::tilemap_component& map,
    const genie::tileset_asset& tileset,
    tile_coord cell,
    genie::vec2 p,
    float radius) {
  std::vector<genie::ao_band> bands;
  genie::tile_ao_rings(map, &tileset, cell, 0, radius, bands);
  float left = 1.0f - occlusion_at(genie::tile_ao_mask(map, tileset, cell), radius, 1.0f, p);
  for (const genie::ao_band& band : bands)
    for (const auto& tri : {std::array<size_t, 3>{0, 1, 2}, std::array<size_t, 3>{0, 2, 3}}) {
      const genie::vec2 a = band.at[tri[0]], u = band.at[tri[1]] - a, v = band.at[tri[2]] - a, q = p - a;
      const float det = u.x * v.y - u.y * v.x;
      if (std::abs(det) < 1e-9f)
        continue;
      const float s = (q.x * v.y - q.y * v.x) / det, t = (u.x * q.y - u.y * q.x) / det;
      if (s < 0.0f || t <= 0.0f || s + t > 1.0f)
        continue;
      left *= 1.0f - (band.occlusion[tri[0]] * (1 - s - t) + band.occlusion[tri[1]] * s + band.occlusion[tri[2]] * t);
      break;
    }
  return 1.0f - left;
}

} // namespace

struct TilemapAoShapes : public TilemapAo {
  void put(tile_coord cell, const char* name, uint8_t turns = 0, uint8_t color = 1) {
    genie::block_ref block;
    block.shape = *genie::parse_block_shape(name);
    block.turns = turns;
    block.color = color;
    map->set_blocks({cell}, 0, block);
  }
  /// At @p x, @p y of the map, in cells.
  float at(float x, float y, float radius = 0.35f) const {
    const tile_coord cell{static_cast<int32_t>(std::floor(x)), static_cast<int32_t>(std::floor(y))};
    return floor_occlusion(
        *map, *tileset, cell, {x - static_cast<float>(cell.x), y - static_cast<float>(cell.y)}, radius);
  }
};

TEST_F(TilemapAoShapes, TheFloorDarkensAlongTheOutlineOfAColumn) {
  paint_floor();
  put({1, 1}, "cylinder");
  for (const tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
    paint({1, 1}, {side, 0}); // painted sides do not make it a square
  EXPECT_EQ(mask({2, 1}), 0);
  EXPECT_EQ(mask({2, 2}), 0);
  for (int i = 0; i < 36; ++i) {
    const float turn = static_cast<float>(i) * 0.1745f + 0.01f;
    auto away = [&](float d) { return at(1.5f + (0.5f + d) * std::cos(turn), 1.5f + (0.5f + d) * std::sin(turn)); };
    EXPECT_NEAR(away(0.02f), 1.0f - 0.02f / 0.35f, 0.08f) << i;
    EXPECT_NEAR(away(0.175f), 0.5f, 0.08f) << i;
    EXPECT_LT(away(0.36f), 0.02f) << i;
  }
}

TEST_F(TilemapAoShapes, ARowOfShapesDarkensAsOne) {
  paint_floor();
  put({0, 1}, "slab");
  put({1, 1}, "slab");
  put({2, 1}, "cube");
  const float open = at(0.5f, 2.1f);
  EXPECT_NEAR(open, 1.0f - 0.1f / 0.35f, 1e-3f);
  for (const float x : {0.8f, 0.97f, 1.03f, 1.2f, 1.8f, 1.97f, 2.03f, 2.2f})
    EXPECT_NEAR(at(x, 2.1f), open, 1e-3f) << x;
  EXPECT_LT(at(-0.2f, 2.1f), open); // round the end
}

TEST_F(TilemapAoShapes, WhereAShapeIsLowItDarkensLess) {
  paint_floor();
  put({1, 1}, "wedge"); // rises to the north
  EXPECT_GT(at(1.5f, 0.95f), 0.8f);
  EXPECT_LT(at(1.5f, 2.05f), 0.2f);
  EXPECT_GT(at(0.95f, 1.1f), at(0.95f, 1.9f));
  put({1, 1}, "slab_low");
  const float low = at(1.5f, 2.05f);
  put({1, 1}, "slab");
  EXPECT_GT(at(1.5f, 2.05f), low);
}

TEST_F(TilemapAoShapes, FlatHangingAndUnseenShapesDarkenNothing) {
  paint_floor();
  put({1, 1}, "card");
  paint({1, 1}, {tile_face::south, 0});
  EXPECT_EQ(mask({1, 2}), 0);
  EXPECT_EQ(at(1.5f, 2.05f), 0.0f);
  paint({1, 1}, {tile_face::south, 0}, 0);
  put({1, 1}, "cylinder", 0, 0); // neither color nor tile
  EXPECT_EQ(at(1.5f, 2.05f), 0.0f);
  paint({1, 1}, {tile_face::south, 0}, kIgnored);
  EXPECT_EQ(at(1.5f, 2.05f), 0.0f);
  paint({1, 1}, {tile_face::south, 0});
  EXPECT_GT(at(1.5f, 2.05f), 0.5f);
}

TEST_F(TilemapAoShapes, AWallBesideAColumnIsNotDarkenedByTheSidesItDoesNotFill) {
  paint_floor();
  put({1, 1}, "cylinder");
  paint({1, 1}, {tile_face::west, 0});
  paint({1, 1}, {tile_face::floor, 1}); // its top
  paint({0, 0}, {tile_face::south, 0});
  paint({1, 0}, {tile_face::south, 0}); // right behind the column
  EXPECT_EQ(mask({0, 0}, {tile_face::south, 0}), genie::kAoDown);
  EXPECT_EQ(mask({1, 0}, {tile_face::south, 0}), genie::kAoDown);
  EXPECT_TRUE(mask({1, 1}, {tile_face::west, 0}) & genie::kAoDown); // the column's own foot
  EXPECT_TRUE(mask({1, 1}, {tile_face::south, 0}) & genie::kAoDown); // without a tile: its color
}

TEST_F(TilemapAoShapes, ShadingIsContinuousAcrossCells) {
  // Of one height: beside a lower shape the darkening changes at the border.
  const char* shapes[] = {"cylinder", "column", "half", "diagonal", "quarter", "rounded", "panel", "cube"};
  std::mt19937 random(7);
  for (int round = 0; round < 60; ++round) {
    map = new_map();
    paint_floor();
    for (int i = 0; i < 9; ++i)
      put({static_cast<int32_t>(random() % 7) - 2, static_cast<int32_t>(random() % 7) - 2},
          shapes[random() % 8],
          static_cast<uint8_t>(random() % 4));
    auto covered = [&](tile_coord cell, genie::vec2 p) {
      const genie::block_ref block = map->block_at(cell, 0);
      return !block.thin() && genie::shape_of(block).contains(p, 0.02f);
    };
    // Where three shapes meet in a corner their rings overlap a little differently in each cell.
    auto crowded = [&](tile_coord corner) {
      int blocks = 0;
      for (int32_t i = 0; i < 4; ++i)
        blocks += !map->block_at({corner.x - i % 2, corner.y - i / 2}, 0).thin();
      return blocks > 2;
    };
    for (int32_t y = -1; y < 4; ++y)
      for (int32_t x = -1; x < 4; ++x)
        for (float along = 0.033f; along < 1.0f; along += 0.0667f) {
          constexpr float kIn = 2e-4f;
          if (!crowded({x + 1, y}) && !crowded({x + 1, y + 1}) && !covered({x, y}, {1.0f, along}) &&
              !covered({x + 1, y}, {0.0f, along})) {
            EXPECT_NEAR(
                floor_occlusion(*map, *tileset, {x, y}, {1.0f - kIn, along}, 0.35f),
                floor_occlusion(*map, *tileset, {x + 1, y}, {kIn, along}, 0.35f),
                0.06f)
                << round << " east of " << x << "," << y << " at " << along;
          }
          if (!crowded({x, y + 1}) && !crowded({x + 1, y + 1}) && !covered({x, y}, {along, 1.0f}) &&
              !covered({x, y + 1}, {along, 0.0f})) {
            EXPECT_NEAR(
                floor_occlusion(*map, *tileset, {x, y}, {along, 1.0f - kIn}, 0.35f),
                floor_occlusion(*map, *tileset, {x, y + 1}, {along, kIn}, 0.35f),
                0.06f)
                << round << " south of " << x << "," << y << " at " << along;
          }
        }
  }
}

TEST_F(TilemapAoShapes, TheCacheKeepsTheRingsOfTheMapsRadius) {
  paint_floor();
  genie::tilemap_ao_cache cache;
  cache.sync(*map, tileset.get());
  EXPECT_TRUE(cache.rings({2, 1}, 0).empty());
  const uint64_t empty = cache.memory_bytes();
  put({1, 1}, "column");
  cache.sync(*map, tileset.get());
  std::vector<genie::ao_band> expected;
  genie::tile_ao_rings(*map, tileset.get(), {1, 1}, 0, map->ao_radius(), expected);
  ASSERT_FALSE(expected.empty());
  ASSERT_EQ(cache.rings({1, 1}, 0).size(), expected.size());
  EXPECT_GT(cache.memory_bytes(), empty);
  EXPECT_TRUE(cache.rings({9, 9}, 0).empty());

  const float reach = cache.rings({1, 1}, 0)[0].at[3].y;
  (*map)["ao_radius"_key] = 0.1f;
  cache.sync(*map, tileset.get());
  EXPECT_NE(cache.rings({1, 1}, 0)[0].at[3].y, reach);
}
