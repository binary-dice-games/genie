// MIT License © 2026 Binary Dice Games
/// @file test_building_draw.cpp
/// @brief What a map with buildings draws without pictures, and in which order
///        (spec/75_buildings/DESIGN.md sections 3.3 and 4).
#include "src/assets/tileset_asset.hpp"
#include "src/scene/block_order.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/object.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <random>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::tile_coord;
using genie::tile_face;
using genie::vec2;
using genie::view_heading;

namespace {

constexpr float kCell = 32.0f;
constexpr int32_t kEdge = 6; ///< Boxes of every size up to this.

/// Building "WxDxH" is group and tile `id_of(w, d, h)`.
int32_t id_of(int32_t w, int32_t d, int32_t h) { return w * 100 + d * 10 + h; }

genie::tileset_definition every_size() {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  for (int32_t w = 1; w <= kEdge; ++w)
    for (int32_t d = 1; d <= kEdge; ++d)
      for (int32_t h = 1; h <= 4; ++h) {
        genie::tile_group g;
        g.id = id_of(w, d, h);
        g.name = std::to_string(w) + "x" + std::to_string(d) + "x" + std::to_string(h);
        g.kind = genie::tile_group_kind::Building;
        g.box = {w, d, h};
        g.color = {0.2f, 0.4f, 0.6f, 1.0f};
        g.variants = {{g.id}};
        def.groups.push_back(g);
        genie::tile_def t;
        t.id = t.group = g.id;
        def.tiles.push_back(t);
      }
  def.next_group_id = def.next_tile_id = 10000;
  return def;
}

struct BuildingDraw : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
    static const genie::tileset_definition def = every_size();
    ts_ = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    ts_->set_definition(def);
    (*ts_)["state"_key] = "loaded"_key;
    obj_ = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    clear();
  }

  void clear() {
    map_ = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    (*map_)["cell_size"_key] = std::vector<float>{kCell, kCell};
    map_->use_assets(ts_, nullptr);
    obj_->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_)});
  }

  bool put(tile_coord cell, int32_t level, int32_t w, int32_t d, int32_t h, int turns = 0) {
    const auto b = genie::make_building(*ts_->group(id_of(w, d, h)), cell, level, turns);
    if (genie::building_blocked(map_->buildings(), b))
      return false;
    genie::apply_writes(*map_, genie::building_writes(*map_, b));
    return true;
  }

  void cube(tile_coord cell, int32_t level) {
    map_->set_blocks({cell}, level, {*genie::parse_block_shape("cube"), 0, false, {}, 3});
  }

  std::shared_ptr<genie::tileset_asset> ts_;
  std::shared_ptr<genie::object> obj_;
  std::shared_ptr<genie::tilemap_component> map_;
};

/// How a scene is looked at: what `view_2d` does, spelled out.
struct eye {
  view_heading heading = view_heading::north;
  float slope = 0.0f; ///< `view_2d::perspective`, unsquashed.
  bool side = false;
  float level = 1.5f; ///< Height of a side view's eye.
  vec2 camera{};      ///< World.

  float squash() const { return side ? 0.0f : genie::is_diagonal(heading) ? genie::kIsometricSquash : 1.0f; }
};

/// A box, floor or card, as the test sees it.
struct thing {
  genie::volume_item item;
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z0 = 0, z1 = 0; ///< World; a card's are in view space.
  bool card = false;
};

/// Marches from the viewer along the line of sight of a screen point and
/// returns where each of @p things is met: view depth, by index.
std::map<size_t, float> met_by(const eye& look, const std::vector<thing>& things, vec2 screen) {
  genie::view_2d turned;
  turned.heading = look.heading;
  const vec2 camera = turned.turn_vector(look.camera);
  const float slope = look.slope * (genie::is_diagonal(look.heading) ? genie::kIsometricSquash : 1.0f);
  std::map<size_t, float> met;
  std::map<size_t, int> inside;
  constexpr float kStep = 0.5f;
  float last_z = 1e30f;
  for (float y = camera.y + 420.0f; y > camera.y - 420.0f; y -= kStep) {
    const float depth = std::max(1.0f - slope * (y - camera.y), 0.05f);
    const vec2 at = turned.unturn_vector({camera.x + screen.x * depth, y});
    const float z = look.side ? look.level * kCell - screen.y * depth : (y - camera.y) * look.squash() - screen.y * depth;
    for (size_t i = 0; i < things.size(); ++i) {
      const thing& t = things[i];
      if (t.card) {
        if (y <= t.y0 && y > t.y0 - kStep && std::abs(camera.x + screen.x * depth - (t.x0 + t.x1) * 0.5f) < (t.x1 - t.x0) * 0.5f &&
            z > t.z0 && z < t.z1)
          met.emplace(i, y);
        continue;
      }
      if (at.x < t.x0 || at.y < t.y0 || at.x > t.x1 || at.y > t.y1)
        continue;
      if (t.z0 == t.z1 ? (z <= t.z0 && last_z > t.z0) || (z >= t.z0 && last_z < t.z0) : z > t.z0 && z < t.z1)
        if (++inside[i] == (t.z0 == t.z1 ? 1 : 4)) // a grazed edge is no meeting
          met.emplace(i, y);
    }
    last_z = z;
  }
  return met;
}

} // namespace

// ── What is drawn ────────────────────────────────────────────────────────────

TEST_F(BuildingDraw, ItsBoxIsDrawnInTheGroupsColor) {
  ASSERT_TRUE(put({1, 2}, 1, 3, 2, 2, 1));
  const auto drawn = genie::visible_walls(*map_, {{0, 0}}, 0.0);
  ASSERT_EQ(drawn.size(), 1u);
  EXPECT_EQ(drawn[0].at, (genie::face_ref{tile_face::building_west, 1}));
  ASSERT_NE(drawn[0].building, nullptr);
  const auto quads = genie::block_quads(drawn[0], view_heading::north);
  ASSERT_EQ(quads.size(), 6u);
  genie::rect ground{quads[0].ground[0], quads[0].ground[0]};
  float low = 1e9f, high = -1e9f;
  for (const auto& q : quads) {
    EXPECT_EQ(q.image, -1);
    EXPECT_FALSE(q.side);
    for (size_t i = 0; i < 4; ++i) {
      ground.min = {std::min(ground.min.x, q.ground[i].x), std::min(ground.min.y, q.ground[i].y)};
      ground.max = {std::max(ground.max.x, q.ground[i].x), std::max(ground.max.y, q.ground[i].y)};
      low = std::min(low, q.heights[i]);
      high = std::max(high, q.heights[i]);
    }
  }
  // Turned west its 3 cells run along y.
  EXPECT_EQ(ground.min, (vec2{1 * kCell, 2 * kCell}));
  EXPECT_EQ(ground.max, (vec2{3 * kCell, 5 * kCell}));
  EXPECT_EQ(low, 1 * kCell);
  EXPECT_EQ(high, 3 * kCell);
  // A view shows the sides it sees only.
  genie::view_2d view;
  view.heading = view_heading::north_east;
  const auto faces = genie::face_view_of(view);
  EXPECT_EQ(genie::block_quads(drawn[0], view.heading, false, genie::cell_sides_seen(faces, drawn[0])).size(), 3u);
}

TEST_F(BuildingDraw, ItsChunkReachesAsFarAsIt) {
  ASSERT_TRUE(put({14, 15}, 0, 6, 3, 2));
  const genie::rect box = genie::tilemap_chunk_world_rect(*map_, {0, 0});
  EXPECT_GE(box.max.x, 20 * kCell);
  EXPECT_GE(box.max.y, 18 * kCell);
  EXPECT_LE(box.min.y, -2 * kCell); // and as high as it rises
  // Its other chunks do not draw it again.
  EXPECT_EQ(genie::visible_walls(*map_, {{0, 0}, {1, 0}, {0, 1}, {1, 1}}, 0.0).size(), 1u);
  EXPECT_TRUE(genie::visible_walls(*map_, {{1, 0}, {0, 1}, {1, 1}}, 0.0).empty());
}

TEST_F(BuildingDraw, VolumesAndSlicesTakeItWhole) {
  ASSERT_TRUE(put({0, 0}, 0, 4, 2, 2));
  const auto shown = [&](genie::cull_volume v) {
    genie::cull_volume_set volumes(kCell);
    volumes.add(v);
    const genie::map_cull cull = volumes.for_map(*map_);
    genie::face_view view;
    view.cull = &cull;
    return !genie::visible_walls(*map_, {{0, 0}}, 0.0, view).empty();
  };
  genie::cull_volume hides;
  hides.box = {{0, 0, 0}, {2 * kCell, 3 * kCell, 4 * kCell}}; // its west half
  hides.include = false;
  EXPECT_TRUE(shown(hides));
  hides.box.max.x = 3 * kCell; // and the cell in the middle
  EXPECT_FALSE(shown(hides));
}

// ── Order ────────────────────────────────────────────────────────────────────

TEST_F(BuildingDraw, WhatIsMetFirstIsDrawnLast) {
  const eye eyes[] = {{view_heading::north_east}, {view_heading::north_west}, {view_heading::south_east},
      {view_heading::south_west}, {view_heading::north}, {view_heading::east}, {view_heading::north, 0.0015f},
      {view_heading::west, 0.0015f}, {view_heading::north_east, 0.0015f}, {view_heading::north, 0.0015f, true}};
  std::mt19937 rng(3);
  const auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  int compared = 0, with_cards = 0, wrong = 0;
  for (int scene = 0; scene < 150; ++scene) {
    clear();
    eye look = eyes[static_cast<size_t>(scene) % std::size(eyes)];
    look.camera = {static_cast<float>(pick(200)), static_cast<float>(pick(200))};
    std::vector<thing> things;
    for (int i = 0; i < 7; ++i)
      put({pick(5), pick(5)}, pick(3), 1 + pick(4), 1 + pick(4), 1 + pick(3), pick(4));
    for (int i = 0; i < 25; ++i) {
      const tile_coord c{pick(7), pick(7)};
      const int32_t level = pick(4);
      const bool inside = map_->buildings().at(c, level) != nullptr;
      if (i % 3 == 0) {
        if (!inside || !map_->buildings().at(c, level - 1))
          map_->set_tiles({c}, {111}, std::nullopt, {tile_face::floor, level + 1});
      } else if (!inside) {
        cube(c, level);
      }
    }
    std::vector<genie::wall_draw> drawn = genie::visible_walls(*map_, {{0, 0}}, 0.0);
    for (const genie::wall_draw& w : drawn) {
      thing t;
      t.item = genie::wall_volume_item(*map_, w.cell, w.at, look.heading);
      t.x0 = w.origin.x;
      t.y0 = w.origin.y;
      t.x1 = t.x0 + kCell * static_cast<float>(w.shape->cells[0]);
      t.y1 = t.y0 + kCell * static_cast<float>(w.shape->cells[1]);
      t.z0 = w.bottom;
      t.z1 = w.top;
      things.push_back(t);
    }
    // Floors are not drawn without an atlas; they take part in the order.
    for (int32_t level = 1; level < 6; ++level)
      for (int32_t y = 0; y < 7; ++y)
        for (int32_t x = 0; x < 7; ++x)
          if (map_->get_tile({x, y}, std::nullopt, {tile_face::floor, level}) && !map_->buildings().at({x, y}, level)) {
            thing t;
            t.item = genie::wall_volume_item(*map_, {x, y}, {tile_face::floor, level}, look.heading);
            t.x0 = static_cast<float>(x) * kCell, t.x1 = t.x0 + kCell;
            t.y0 = static_cast<float>(y) * kCell, t.y1 = t.y0 + kCell;
            t.z0 = t.z1 = static_cast<float>(level) * kCell;
            things.push_back(t);
          }
    genie::view_2d turned;
    turned.heading = look.heading;
    const size_t solids = things.size();
    for (int i = 0; i < 14; ++i) {
      thing t;
      t.card = true;
      const vec2 p = turned.turn_vector({static_cast<float>(pick(260)) - 16.0f, static_cast<float>(pick(260)) - 16.0f});
      t.item.point = p;
      t.item.z = static_cast<float>(pick(3)) * kCell;
      t.item.half_width = 8.0f;
      t.item.height = 28.0f;
      t.x0 = p.x - 8.0f, t.x1 = p.x + 8.0f, t.y0 = t.y1 = p.y;
      t.z0 = t.item.z, t.z1 = t.z0 + t.item.height;
      // One that cuts into a box has no right order.
      bool cuts = false;
      for (size_t k = 0; k < solids && !cuts; ++k)
        for (float x = t.x0 - 1.0f; x <= t.x1 + 1.0f; x += 1.0f) {
          const vec2 at = turned.unturn_vector({x, p.y});
          const thing& s = things[k];
          cuts = cuts || (at.x > s.x0 - 0.5f && at.y > s.y0 - 0.5f && at.x < s.x1 + 0.5f && at.y < s.y1 + 0.5f &&
                             t.z1 > s.z0 && t.z0 < s.z1 + (s.z0 == s.z1 ? 0.5f : 0.0f) && !(t.z0 >= s.z1));
        }
      if (!cuts)
        things.push_back(t);
    }
    std::vector<genie::volume_item> items;
    for (const thing& t : things)
      items.push_back(t.item);
    const auto side_eye = look.side ? std::optional{look.level} : std::nullopt;
    const auto order = genie::volume_draw_order(
        items, genie::volume_rows_of(*map_, look.heading, look.camera, side_eye, {look.slope, look.side}));
    ASSERT_EQ(order.size(), items.size());
    std::vector<size_t> place(order.size(), order.size());
    for (size_t i = 0; i < order.size(); ++i)
      place[order[i]] = i;
    EXPECT_EQ(std::count(place.begin(), place.end(), order.size()), 0) << "each once";
    for (int n = 0; n < 120; ++n) {
      // Off the lines cells meet at, where a ray would meet both.
      const vec2 screen{static_cast<float>(pick(360)) - 179.63f, static_cast<float>(pick(300)) - 199.41f};
      const auto met = met_by(look, things, screen);
      for (const auto& [a, depth_a] : met)
        for (const auto& [b, depth_b] : met)
          if (depth_a > depth_b + 1.0f) {
            ++compared;
            with_cards += things[a].card || things[b].card;
            if (place[a] < place[b] && ++wrong < 20)
              ADD_FAILURE() << "scene " << scene << (things[a].card ? " card" : " box") << " " << things[a].x0 / kCell
                            << "," << things[a].y0 / kCell << "," << things[a].z0 / kCell << " to " << things[a].x1 / kCell
                            << "," << things[a].y1 / kCell << "," << things[a].z1 / kCell << " under"
                            << (things[b].card ? " card" : " box") << " " << things[b].x0 / kCell << "," << things[b].y0 / kCell
                            << "," << things[b].z0 / kCell << " to " << things[b].x1 / kCell << "," << things[b].y1 / kCell
                            << "," << things[b].z1 / kCell;
          }
    }
  }
  EXPECT_EQ(wrong, 0) << "of " << compared;
  EXPECT_GT(compared, 5000);
  EXPECT_GT(with_cards, 500);
}

TEST_F(BuildingDraw, ObjectsGoAlongEverySideOfALongOne) {
  // No single point of a 6 x 1 box sorts these right.
  for (const bool along_x : {true, false})
    for (const view_heading heading : {view_heading::north, view_heading::north_east, view_heading::south_east}) {
      clear();
      ASSERT_TRUE(put({2, 2}, 0, along_x ? 6 : 1, along_x ? 1 : 6, 1));
      genie::view_2d turned;
      turned.heading = heading;
      const vec2 nearer = turned.unturn_vector({0.0f, 1.0f});
      for (int i = 0; i < 6; ++i)
        for (const int side : {-1, 1}) {
          const float along = (2.5f + static_cast<float>(i)) * kCell, across = (2.5f + static_cast<float>(side)) * kCell;
          const vec2 at = along_x ? vec2{along, across} : vec2{across, along};
          // Cards seen beside it in a quarter view meet nothing of it.
          const float toward = (along_x ? nearer.y : nearer.x) * static_cast<float>(side);
          if (std::abs(toward) < 1e-3f)
            continue;
          genie::volume_item object;
          object.point = turned.turn_vector(at);
          object.half_width = 4.0f;
          object.height = 40.0f;
          const auto order = genie::volume_draw_order(
              {genie::wall_volume_item(*map_, {2, 2}, {tile_face::building_south, 0}, heading), object},
              genie::volume_rows_of(*map_, heading, {}));
          EXPECT_EQ(order[1], toward > 0.0f ? 1u : 0u) << along_x << " " << static_cast<int>(heading) << " " << i;
        }
    }
}

TEST_F(BuildingDraw, AnObjectOnAnOpenCellIsInFront) {
  ASSERT_TRUE(put({0, 0}, 0, 3, 3, 2));
  genie::volume_item object;
  object.point = {1.5f * kCell, 0.3f * kCell};
  object.half_width = 8.0f;
  object.height = 32.0f;
  const auto order = genie::volume_draw_order(
      {genie::wall_volume_item(*map_, {0, 0}, {tile_face::building_south, 0}, view_heading::north), object},
      genie::volume_rows_of(*map_, view_heading::north, {}));
  EXPECT_EQ(order, (std::vector<size_t>{0, 1}));
}

TEST_F(BuildingDraw, OneWithABasementIsNotUnderTheGround) {
  ASSERT_TRUE(put({0, 0}, -1, 2, 2, 3));
  ASSERT_TRUE(put({4, 0}, -2, 2, 2, 2));
  auto walls = genie::visible_walls(*map_, {{0, 0}}, 0.0);
  ASSERT_EQ(walls.size(), 2u);
  EXPECT_EQ(genie::order_walls(*map_, walls, view_heading::north_east, {}), 1u);
  EXPECT_EQ(walls[0].cell, (tile_coord{4, 0}));
}

TEST_F(BuildingDraw, AHalfCircleOfBoxesStillDrawsEachOnce) {
  // Three beams, each resting on the next: no order is right.
  ASSERT_TRUE(put({0, 2}, 0, 4, 1, 1));
  ASSERT_TRUE(put({3, 0}, 1, 1, 4, 1));
  ASSERT_TRUE(put({0, 0}, 1, 1, 2, 2));
  ASSERT_TRUE(put({0, 3}, 1, 3, 1, 1));
  auto walls = genie::visible_walls(*map_, {{0, 0}}, 0.0);
  const size_t count = walls.size();
  genie::order_walls(*map_, walls, view_heading::north_east, {});
  ASSERT_EQ(walls.size(), count);
  for (size_t i = 0; i < count; ++i)
    for (size_t k = i + 1; k < count; ++k)
      EXPECT_FALSE(walls[i].cell == walls[k].cell);
}
