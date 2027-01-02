// MIT License © 2026 Binary Dice Games
/// @file test_block_draw.cpp
/// @brief What a map with blocks draws, in which order, and what it collides,
///        carries and shades with (spec/71_block_shapes).
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/block_order.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/floor_agent_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/tilemap_ao.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <random>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::block_ref;
using genie::tile_coord;
using genie::tile_face;
using genie::vec2;
using genie::view_heading;

namespace {

constexpr float kCell = 32.0f;

struct BlockDraw : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
    obj_ = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    map_ = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    (*map_)["cell_size"_key] = std::vector<float>{kCell, kCell};
    obj_->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_)});
  }

  void put(tile_coord cell, int32_t level, const std::string& shape, uint8_t color = 3, uint8_t turns = 0) {
    map_->set_blocks({cell}, level, {*genie::parse_block_shape(shape), turns, false, {}, color});
  }

  std::vector<genie::wall_draw> walls(const genie::face_view& view = {}) {
    return genie::visible_walls(*map_, {{0, 0}}, 0.0, view);
  }

  /// The draw order of the map's items and @p objects: indices, the map's first.
  std::vector<size_t> order(const std::vector<genie::wall_draw>& drawn, const std::vector<genie::volume_item>& objects,
      view_heading heading = view_heading::north) {
    std::vector<genie::volume_item> items;
    for (const genie::wall_draw& w : drawn)
      items.push_back(genie::wall_volume_item(*map_, w.cell, w.at, heading));
    items.insert(items.end(), objects.begin(), objects.end());
    return genie::volume_draw_order(items, genie::volume_rows_of(*map_, heading, {}));
  }

  std::shared_ptr<genie::object> obj_;
  std::shared_ptr<genie::tilemap_component> map_;
};

genie::volume_item object_at(vec2 point, float z, float half_width = 8.0f, float height = 32.0f) {
  genie::volume_item item;
  item.wall = false;
  item.point = point;
  item.z = z;
  item.half_width = half_width;
  item.height = height;
  return item;
}

size_t place_of(const std::vector<size_t>& order, size_t item) {
  return static_cast<size_t>(std::find(order.begin(), order.end(), item) - order.begin());
}

} // namespace

// ── What is drawn ────────────────────────────────────────────────────────────

TEST_F(BlockDraw, AColoredBlockNeedsNoTileset) {
  put({1, 2}, 0, "wedge");
  const auto drawn = walls();
  ASSERT_EQ(drawn.size(), 1u);
  EXPECT_EQ(drawn[0].at, (genie::face_ref{tile_face::block, 0}));
  ASSERT_NE(drawn[0].shape, nullptr);
  EXPECT_EQ(drawn[0].shape->name, "wedge");
  EXPECT_FALSE(genie::block_quads(drawn[0], view_heading::north).empty());
  // Without a color nothing of it shows until its slots are painted.
  put({1, 2}, 0, "wedge", 0);
  EXPECT_TRUE(genie::block_quads(walls().at(0), view_heading::north).empty());
}

TEST_F(BlockDraw, SidesAgainstAColoredNeighbourAreLeftOut) {
  put({0, 0}, 0, "cube");
  const size_t alone = genie::block_quads(walls().at(0), view_heading::north).size();
  put({1, 0}, 0, "cube");
  put({0, 0}, 1, "cube");
  for (const genie::wall_draw& w : walls())
    if (w.cell == tile_coord{0, 0} && w.at.level == 0) {
      EXPECT_EQ(genie::block_quads(w, view_heading::north).size(), alone - 2);
      EXPECT_EQ(genie::block_quads(w, view_heading::north, /*all=*/true).size(), alone);
    }
}

TEST_F(BlockDraw, BlocksOutsideTheScreenAreLeftOutAndNoneThatShows) {
  std::vector<tile_coord> chunks;
  for (int32_t y = -1; y <= 0; ++y)
    for (int32_t x = -1; x <= 0; ++x)
      chunks.push_back({x, y});
  for (int32_t y = -16; y < 16; ++y)
    for (int32_t x = -16; x < 16; ++x)
      put({x, y}, (x + y) & 1 ? 2 : 0, x % 3 == 0 ? "wedge" : "cube");
  for (const genie::view_pitch pitch : {genie::view_pitch::top, genie::view_pitch::side, genie::view_pitch::isometric})
    for (const float perspective : {0.0f, 0.5f})
      for (const view_heading heading : {view_heading::north, view_heading::east, view_heading::south, view_heading::west})
        for (const float lift : {0.0f, 40.0f}) {
          const bool isometric = pitch == genie::view_pitch::isometric;
          if (isometric && perspective != 0.0f)
            continue; // always parallel
          genie::view_2d view{{40.0f, 10.0f}, 1.0f, {200.0f, 150.0f}, {}, perspective};
          view.pitch = pitch;
          view.heading = isometric ? genie::diagonal_heading(heading) : heading;
          view.horizon = perspective != 0.0f ? 16.0f : 0.0f;
          view.lift = lift;
          genie::face_view shows = genie::face_view_of(view);
          const auto all = genie::visible_walls(*map_, chunks, 0.0, shows);
          shows.screen = view;
          const auto kept = genie::visible_walls(*map_, chunks, 0.0, shows);
          EXPECT_LT(kept.size(), all.size() / 2);
          const genie::view_2d north = view.facing_north();
          size_t on_screen = 0;
          for (const genie::wall_draw& w : all) {
            bool shown = false;
            for (const genie::block_quad& q : genie::block_quads(w, view.heading, true))
              for (size_t i = 0; i < 4; ++i) {
                const vec2 g = view.turn(q.ground[i]);
                const vec2 clip = north.to_clip_raised(g, {g.x, g.y - q.heights[i]});
                shown = shown || (std::abs(clip.x) < 1.0f && std::abs(clip.y) < 1.0f);
              }
            if (!shown)
              continue;
            ++on_screen;
            EXPECT_TRUE(std::any_of(kept.begin(), kept.end(), [&](const genie::wall_draw& k) {
              return k.cell == w.cell && k.at == w.at;
            })) << "cell " << w.cell.x << ", " << w.cell.y << " pitch " << static_cast<int>(pitch) << " perspective "
                << perspective << " heading " << static_cast<int>(heading) << " lift " << lift;
          }
          EXPECT_GT(on_screen, 5u);
        }
}

TEST_F(BlockDraw, FacesTowardHiddenSidesOfTheCellAreSkippedWithoutLosingAny) {
  // Every shape and turn, left and right of the eye.
  int32_t n = 0;
  for (const auto& info : genie::block_shape_catalogue())
    for (uint8_t variant = 0; variant < 8; ++variant, ++n)
      map_->set_blocks({{(n % 16) * 2 - 16, (n / 16) * 2 - 12}}, 0,
          {info.id, static_cast<uint8_t>(variant & 3), info.id != genie::ramp_shape_id() && variant >= 4, {}, 3});
  map_->set_blocks({{1, 15}}, 1, {15, 0, false, {}, 3});
  std::vector<genie::wall_draw> all;
  for (int32_t y = -1; y <= 0; ++y)
    for (int32_t x = -1; x <= 0; ++x)
      for (const genie::wall_draw& w : genie::visible_walls(*map_, {{x, y}}, 0.0))
        all.push_back(w);
  ASSERT_GT(all.size(), 190u);
  const auto same = [](const genie::block_quad& a, const genie::block_quad& b) {
    return a.ground == b.ground && a.heights == b.heights;
  };
  for (const genie::view_pitch pitch : {genie::view_pitch::top, genie::view_pitch::side, genie::view_pitch::isometric})
    for (const float perspective : {0.0f, 0.5f})
      for (const view_heading heading : {view_heading::north, view_heading::east, view_heading::south, view_heading::west}) {
        genie::view_2d view{{40.0f, 10.0f}, 1.0f, {800.0f, 600.0f}, {}, perspective};
        view.pitch = pitch;
        view.heading = pitch == genie::view_pitch::isometric ? genie::diagonal_heading(heading) : heading;
        if (pitch == genie::view_pitch::isometric && perspective != 0.0f)
          continue; // always parallel
        view.horizon = perspective != 0.0f ? 64.0f : 0.0f;
        const genie::face_view shows = genie::face_view_of(view);
        const genie::view_2d north = view.facing_north();
        size_t kept = 0, total = 0;
        for (const genie::wall_draw& w : all) {
          const auto quads = genie::block_quads(w, view.heading, true);
          const auto seen = genie::block_quads(w, view.heading, true, genie::cell_sides_seen(shows, w));
          total += quads.size();
          kept += seen.size();
          for (const genie::block_quad& q : quads) {
            std::array<vec2, 4> p;
            for (size_t i = 0; i < 4; ++i) {
              const vec2 g = view.turn(q.ground[i]);
              p[i] = north.to_screen_raised(g, {g.x, g.y - q.heights[i]});
            }
            float area = 0.0f;
            for (size_t i = 0; i < 4; ++i)
              area += p[i].x * p[(i + 1) % 4].y - p[(i + 1) % 4].x * p[i].y;
            if (area > 0.5f) {
              EXPECT_TRUE(std::any_of(seen.begin(), seen.end(), [&](const auto& k) { return same(k, q); }))
                  << w.shape->name << " pitch " << static_cast<int>(pitch) << " perspective " << perspective
                  << " heading " << static_cast<int>(heading) << " area " << area;
            }
          }
        }
        // From the side only one of the cell's six sides shows.
        if (pitch == genie::view_pitch::side && perspective == 0.0f)
          EXPECT_LT(kept * 2, total);
        else
          EXPECT_LT(kept, total);
      }
}

TEST_F(BlockDraw, FlatShapesShowOneTileFromEveryView) {
  put({0, 0}, 0, "card", 0);
  put({1, 0}, 0, "sheet", 0);
  for (genie::wall_draw w : walls()) {
    ASSERT_TRUE(w.shape && w.shape->flat);
    EXPECT_TRUE(genie::block_quads(w, view_heading::north).empty()) << "neither tile nor color";
    w.slots[static_cast<size_t>(tile_face::south)] = 7; // painted once
    const bool card = w.shape->faces_view;
    for (const view_heading h : {view_heading::north, view_heading::south, view_heading::east}) {
      const auto quads = genie::block_quads(w, h, true);
      ASSERT_EQ(quads.size(), card ? 1u : 2u);
      for (const genie::block_quad& q : quads) {
        EXPECT_EQ(q.image, 7);
        EXPECT_EQ(q.side, tile_face::south) << "painting it changes that tile";
      }
      if (!card) {
        // Each point shows the same part of the picture on both faces.
        EXPECT_EQ(quads[0].ground[0], quads[1].ground[1]);
        EXPECT_EQ(quads[0].uv[0], quads[1].uv[1]);
      }
    }
    // Its own tile on another side wins there.
    w.slots[static_cast<size_t>(tile_face::north)] = 9;
    const auto back = genie::block_quads(w, view_heading::south, true);
    EXPECT_EQ(back.back().image, 9);
  }
}

TEST_F(BlockDraw, AColoredThinWallIsAPanelPerSide) {
  using genie::block_side_bit;
  map_->set_blocks({{0, 0}}, 0,
      {static_cast<uint16_t>(block_side_bit(tile_face::south) | block_side_bit(tile_face::west)), 0, false, {}, 5});
  const auto drawn = walls();
  ASSERT_EQ(drawn.size(), 2u);
  for (const genie::wall_draw& w : drawn) {
    ASSERT_NE(w.shape, nullptr);
    EXPECT_TRUE(w.at.face == tile_face::south || w.at.face == tile_face::west);
  }
  // A picture of the blocks alone shows painted walls the same way.
  map_->set_blocks({{0, 0}}, 0, {});
  map_->set_tiles({{0, 0}}, {1}, std::nullopt, {tile_face::south, 0});
  EXPECT_TRUE(walls().empty()); // no tileset: no tile
  genie::face_view solid;
  solid.solid = true;
  EXPECT_EQ(walls(solid).size(), 1u);
}

TEST_F(BlockDraw, AWallCellNamesItsBlock) {
  put({3, 1}, 2, "cylinder");
  const auto one = genie::wall_at(*map_, {3, 1}, {tile_face::block, 2}, 0.0);
  ASSERT_EQ(one.size(), 1u);
  EXPECT_EQ(one[0].shape, walls().at(0).shape);
}

// ── Order ────────────────────────────────────────────────────────────────────

TEST_F(BlockDraw, WhatIsDrawnLastIsWhatIsNearest) {
  // Along the line of sight of a screen point, the block met first must be the
  // last one drawn there. Marched through the shapes' heights, not their quads.
  const char* names[] = {"cube", "slab", "wedge", "stairs", "cylinder", "cone", "gable", "half", "diagonal"};
  std::mt19937 rng(7);
  const auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  int compared = 0;
  for (int scene = 0; scene < 24; ++scene) {
    for (int level = 0; level < 3; ++level)
      for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) {
          map_->set_blocks({{x, y}}, level, {});
          if (pick(2))
            put({x, y}, level, names[pick(9)], 2, static_cast<uint8_t>(pick(4)));
        }
    const view_heading heading = std::array{view_heading::north, view_heading::east, view_heading::north_east,
        view_heading::south_west}[static_cast<size_t>(scene % 4)];
    const float squash = genie::is_diagonal(heading) ? genie::kIsometricSquash : 1.0f;
    genie::view_2d turned;
    turned.heading = heading;
    const auto drawn = walls();
    const auto sorted = order(drawn, {}, heading);
    for (int n = 0; n < 60; ++n) {
      const vec2 ground = turned.turn_vector({static_cast<float>(pick(960)) * 0.1f, static_cast<float>(pick(960)) * 0.1f});
      const vec2 screen{ground.x, ground.y * squash - static_cast<float>(pick(96))};
      std::optional<size_t> last;
      for (const size_t i : sorted)
        for (const genie::block_quad& q : genie::block_quads(drawn[i], heading)) {
          bool in = true;
          for (size_t k = 0; k < 4; ++k) {
            const auto shown = [&](size_t c) {
              const vec2 g = turned.turn_vector(q.ground[c]);
              return vec2{g.x, g.y * squash - q.heights[c]};
            };
            const vec2 a = shown(k), edge = shown((k + 1) % 4) - a, to = screen - a;
            const float cross = edge.x * to.y - edge.y * to.x;
            in = in && (edge.length() < 1e-4f || cross > -0.01f * edge.length()); // seen from outside
          }
          if (in)
            last = i;
        }
      if (!last)
        continue;
      // The solid met first along the line of sight of screen point @p seen.
      const auto met = [&](vec2 seen) {
        std::optional<size_t> first;
        for (float z = 96.0f; z > 0.0f && !first; z -= 0.1f) {
          const vec2 at = turned.unturn_vector({seen.x, (seen.y + z) / squash}) / kCell;
          const tile_coord cell{static_cast<int32_t>(std::floor(at.x)), static_cast<int32_t>(std::floor(at.y))};
          const int32_t level = static_cast<int32_t>(z / kCell);
          for (size_t i = 0; i < drawn.size(); ++i)
            if (drawn[i].cell == cell && drawn[i].at.level == level)
              if (const auto h = drawn[i].shape->height_at(
                      {at.x - static_cast<float>(cell.x), at.y - static_cast<float>(cell.y)});
                  h && *h * kCell >= z - static_cast<float>(level) * kCell)
                first = i;
        }
        return first;
      };
      const auto first = met(screen);
      if (!first)
        continue;
      // Points on the outline of a shape may fall on either side.
      bool outline = false;
      for (const vec2 off : {vec2{0.4f, 0.0f}, vec2{-0.4f, 0.0f}, vec2{0.0f, 0.4f}, vec2{0.0f, -0.4f}})
        outline = outline || met(screen + off) != first;
      if (outline)
        continue;
      ++compared;
      EXPECT_EQ(drawn[*first].cell, drawn[*last].cell) << "scene " << scene << " at " << screen.x << "," << screen.y << ": "
          << drawn[*first].shape->name << " " << drawn[*first].cell.x << "," << drawn[*first].cell.y << " level "
          << drawn[*first].at.level << " under " << drawn[*last].shape->name << " " << drawn[*last].cell.x << ","
          << drawn[*last].cell.y << " level " << drawn[*last].at.level;
      EXPECT_EQ(drawn[*first].at.level, drawn[*last].at.level) << "scene " << scene;
    }
  }
  EXPECT_GT(compared, 300);
}

TEST_F(BlockDraw, AnObjectElsewhereDoesNotReorderBlocks) {
  // Without objects the order takes a short way (spec/72 GEO-3): it must be
  // that of the long one.
  std::mt19937 rng(11);
  const auto& catalogue = genie::block_shape_catalogue();
  for (int scene = 0; scene < 16; ++scene) {
    for (int32_t level = 0; level < 2; ++level)
      for (int32_t y = 0; y < 5; ++y)
        for (int32_t x = 0; x < 5; ++x) {
          const uint32_t n = rng() % 32;
          map_->set_blocks(
              {{x, y}},
              level,
              n < catalogue.size() ? block_ref{catalogue[n].id, static_cast<uint8_t>(rng() % 4), false, {}, 3}
                                   : block_ref{static_cast<uint16_t>(rng() % 16), 0, false, {}, 3});
        }
    const auto drawn = walls();
    for (const view_heading heading :
         {view_heading::north, view_heading::east, view_heading::north_west, view_heading::south_east}) {
      auto with = order(drawn, {object_at({5000.0f, 5000.0f}, 0.0f)}, heading);
      EXPECT_EQ(std::erase(with, drawn.size()), 1u);
      EXPECT_EQ(order(drawn, {}, heading), with) << "scene " << scene;
    }
  }
}

TEST_F(BlockDraw, ReadingThroughChunksGivesWhatTheMapHolds) {
  // Cells on both sides of the chunk borders, on more levels and faces than
  // the reader has places (spec/72 GEO-1).
  std::mt19937 rng(5);
  for (int32_t level = -3; level < 6; ++level)
    for (const int32_t y : {-17, -16, -1, 0, 15, 16})
      for (const int32_t x : {-17, -16, -1, 0, 15, 16, 200}) {
        map_->set_tiles(
            {{x, y}},
            {static_cast<int32_t>(1 + rng() % 9)},
            std::nullopt,
            {static_cast<tile_face>(1 + rng() % 4), level});
        if (rng() % 2)
          map_->set_blocks(
              {{x, y}}, level, {static_cast<uint16_t>(rng() % 43), static_cast<uint8_t>(rng() % 4), false, {}, 1});
      }
  const genie::tile_reader tiles(*map_);
  for (int pass = 0; pass < 2; ++pass)
    for (int32_t level = -4; level < 7; ++level)
      for (const int32_t y : {-17, -16, -1, 0, 1, 15, 16})
        for (const int32_t x : {-17, -16, -1, 0, 1, 15, 16, 200}) {
          EXPECT_EQ(tiles.block({x, y}, level), map_->block_at({x, y}, level));
          EXPECT_EQ(tiles.thin_wall_sides({x, y}, level), map_->thin_wall_sides({x, y}, level));
          for (const tile_face face : {tile_face::floor, tile_face::south, tile_face::west})
            EXPECT_EQ(tiles({x, y}, {face, level}), map_->get_tile({x, y}, std::nullopt, {face, level}));
        }
}

TEST_F(BlockDraw, ObjectsAreInFrontBehindOrOnTop) {
  put({2, 2}, 0, "cube");
  const auto drawn = walls();
  const auto after = [&](vec2 point, float z) { return place_of(order(drawn, {object_at(point, z)}), 1) == 1; };
  EXPECT_TRUE(after({80.0f, 100.0f}, 0.0f));  // in front of it
  EXPECT_FALSE(after({80.0f, 60.0f}, 0.0f));  // behind it
  EXPECT_TRUE(after({80.0f, 80.0f}, 32.0f));  // on it
  EXPECT_TRUE(after({80.0f, 66.0f}, 32.0f));  // on its far edge
  put({2, 2}, 0, "stairs");
  const auto steps = walls();
  EXPECT_EQ(place_of(order(steps, {object_at({80.0f, 90.0f}, 6.0f)}), 1), 1u); // on the low steps
}

TEST_F(BlockDraw, BlocksOfASecondMapAreOrderedOnTheGridOfTheFirst) {
  // A wall of three cells from north to south, whose middle is another map's.
  put({2, 2}, 0, "cube");
  put({2, 4}, 0, "cube");
  auto other = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto door = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*door)["cell_size"_key] = std::vector<float>{kCell, kCell};
  other->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(2.0f * kCell, 3.0f * kCell);
  other->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  door->bind_owner(*other);
  door->set_blocks({{0, 0}}, 0, {*genie::parse_block_shape("panel"), 1, false, {}, 3});
  const genie::tilemap_places own(*map_, view_heading::north), its(*door, view_heading::north, map_.get());
  const genie::volume_item item = its.wall_item({0, 0}, {tile_face::block, 0});
  EXPECT_EQ(item.cell, (tile_coord{2, 3}));
  EXPECT_EQ(item.level, 0);
  const auto rows = genie::volume_rows_of(*map_, view_heading::north, {});
  const std::vector<size_t> back_to_front{1, 2, 0};
  EXPECT_EQ(genie::volume_draw_order({own.wall_item({2, 4}, {tile_face::block, 0}),
                own.wall_item({2, 2}, {tile_face::block, 0}), item}, rows), back_to_front);
  EXPECT_EQ(genie::tilemap_places(*door, view_heading::north).wall_item({0, 0}, {tile_face::block, 0}).cell,
      (tile_coord{0, 0}));
}

TEST_F(BlockDraw, AMapWithoutBlocksKeepsItsOrder) {
  EXPECT_FALSE(genie::volume_rows_of(*map_, view_heading::north, {}).blocks);
  put({0, 0}, 0, "cube");
  EXPECT_TRUE(genie::volume_rows_of(*map_, view_heading::north, {}).blocks);
}

// ── Collision, floors and light ──────────────────────────────────────────────

TEST_F(BlockDraw, BlocksCollideByTheirShapeUnlessToldNotTo) {
  const genie::tileset_asset* ts = genie::collision_tileset(*map_, nullptr);
  EXPECT_EQ(ts, nullptr); // nothing to collide with
  for (int x = 0; x < 3; ++x)
    put({x, 0}, 0, "cube");
  put({5, 5}, 0, "cylinder");
  ts = genie::collision_tileset(*map_, nullptr);
  ASSERT_NE(ts, nullptr);
  auto feet = genie::tilemap_chunk_block_collision(*map_, *ts, {0, 0}, 0);
  ASSERT_EQ(feet.size(), 2u); // the cubes as one
  for (const auto& f : feet)
    EXPECT_LE(f.polygon.size(), 8u);
  map_->set_blocks({{5, 5}}, 0, {*genie::parse_block_shape("cylinder"), 0, false, genie::block_collision::none, 1});
  EXPECT_FALSE(genie::tilemap_block_solid(*map_, ts, {5, 5}, 0));
  // An unpainted block that follows its tiles has none to stop anything.
  map_->set_blocks(
      {{5, 5}}, 0, {*genie::parse_block_shape("cylinder"), 0, false, genie::block_collision::from_tiles, 1});
  EXPECT_FALSE(genie::tilemap_block_solid(*map_, ts, {5, 5}, 0));
  EXPECT_EQ(genie::tilemap_chunk_block_collision(*map_, *ts, {0, 0}, 0).size(), 1u);
}

TEST_F(BlockDraw, AColoredThinWallIsSolid) {
  map_->set_blocks({{0, 0}, {1, 0}}, 0, {genie::block_side_bit(tile_face::south), 0, false, {}, 2});
  const auto* ts = genie::collision_tileset(*map_, nullptr);
  ASSERT_NE(ts, nullptr);
  EXPECT_EQ(genie::tilemap_chunk_wall_collision(*map_, *ts, {0, 0}).size(), 1u);
  EXPECT_EQ(genie::tilemap_chunk_occluders(*map_, *ts, {0, 0}).walls.size(), 1u);
}

TEST_F(BlockDraw, FromTheSideABlockIsItsOutline) {
  put({0, 0}, 0, "cube");
  put({1, 0}, 0, "cube");
  put({2, 0}, 0, "wedge", 1, genie::ramp_turns_of(tile_face::ramp_west));
  const auto rows = genie::tilemap_slice_collision(*map_, *genie::collision_tileset(*map_, nullptr));
  ASSERT_EQ(rows.size(), 1u);
  ASSERT_EQ(rows[0].polygons.size(), 2u);
  const auto slope = std::find_if(
      rows[0].polygons.begin(), rows[0].polygons.end(), [](const auto& p) { return p.size() == 3; });
  ASSERT_NE(slope, rows[0].polygons.end());
  for (const vec2 p : *slope)
    EXPECT_TRUE(p.y == 0.0f || (p.y == -kCell && p.x == 2 * kCell)) << p.x << "," << p.y;
}

TEST_F(BlockDraw, FloorAgentsStandOnBlocks) {
  using kind = genie::floor_contact::kind;
  put({0, 0}, 0, "slab_low");
  put({1, 0}, 0, "cube");
  put({2, 0}, 0, "wedge", 1, genie::ramp_turns_of(tile_face::ramp_west));
  auto c = genie::floor_contact_at(*map_, {0.5f, 0.5f}, 0.0f);
  EXPECT_EQ(c.on, kind::floor);
  EXPECT_FLOAT_EQ(c.elevation, 0.25f);
  // Too high a step from the ground; from the top it is its floor.
  EXPECT_FLOAT_EQ(genie::floor_contact_at(*map_, {1.5f, 0.5f}, 0.0f).elevation, 0.0f);
  c = genie::floor_contact_at(*map_, {1.5f, 0.5f}, 1.0f);
  EXPECT_EQ(c.on, kind::floor);
  EXPECT_FLOAT_EQ(c.elevation, 1.0f);
  c = genie::floor_contact_at(*map_, {2.75f, 0.5f}, 0.2f);
  EXPECT_EQ(c.on, kind::ramp);
  EXPECT_NEAR(c.elevation, 0.25f, 1e-4f);
  EXPECT_FLOAT_EQ(genie::surface_below(*map_, {1.5f, 0.5f}, 3.0f), 1.0f);
  EXPECT_FLOAT_EQ(genie::surface_below(*map_, {0.5f, 0.5f}, 3.0f), 0.25f);
}

TEST_F(BlockDraw, BlocksStopLightWithTheirOutline) {
  put({0, 0}, 0, "cube");
  put({1, 0}, 0, "cube");
  put({5, 5}, 0, "cylinder");
  const auto out = genie::tilemap_chunk_occluders(*map_, *genie::collision_tileset(*map_, nullptr), {0, 0});
  EXPECT_EQ(out.loops.size(), 1u);
  EXPECT_EQ(out.shapes.size(), 1u);
}

TEST_F(BlockDraw, ColoredBlocksCreaseWithWhatIsBesideThem) {
  put({0, 0}, 0, "cube");
  put({0, 0}, 1, "cube");
  put({0, 1}, 0, "cube");
  const auto ts = genie::collision_tileset(*map_, nullptr);
  // The top of the near cube meets the south side of the upper one.
  EXPECT_NE(genie::tile_ao_mask(*map_, *ts, {0, 1}, {tile_face::floor, 1}) & genie::kAoUp, 0);
  EXPECT_EQ(genie::tile_ao_mask(*map_, *ts, {0, 1}, {tile_face::south, 0}), 0);
}
