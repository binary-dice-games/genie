// MIT License © 2026 Binary Dice Games
/// @file nav_manager.cpp
/// @brief Registers and implements the per-session navigation-mesh driver.
#include "src/navigation/nav_manager.hpp"
#include "src/navigation/nav_hierarchy.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/logging/genie_log.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/floor_agent_component.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/scene/ref_param.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/nav_blocking_component.hpp"
#include "src/scene/nav_terrain_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

key_t scene_key(const scene& sc) {
  return key_t{sc.get_as<std::string>("name"_key, "")};
}

/// @brief The shape of @p comp in its object's space: a `rigidbody_component`'s
///        is the one physics builds (`rigidbody_collider()`).
shape2d local_shape(object& obj, const shaped_component& comp, asset_manager* assets) {
  if (auto* rb = dynamic_cast<const rigidbody_component*>(&comp))
    return rigidbody_collider(obj, *rb, assets).shape();
  return comp.shape();
}

/// @brief Calls @p fn once per grid cell whose *center* falls inside
///        @p shape (an exact, rotation-aware test via `world.inverse()`, not
///        just an AABB overlap -- see `nav_manager.hpp`'s "Rasterizes scene
///        geometry directly" doc comment). Candidate cells are narrowed first
///        to its world AABB, so this never scans more of the grid than the
///        shape could possibly cover.
void for_each_cell_in_shape(const nav_grid& grid, const transform2d& world, const shape2d& shape,
                             const std::function<void(nav_cell_coord)>& fn) {
  if (!shape.has_area())
    return;
  const rect world_aabb = world.transform_rect(shape.bounds());
  const transform2d inv = world.inverse();

  nav_cell_coord min_c = grid.world_to_cell(world_aabb.min);
  nav_cell_coord max_c = grid.world_to_cell(world_aabb.max);
  for (std::int32_t cy = min_c.cy; cy <= max_c.cy; ++cy) {
    for (std::int32_t cx = min_c.cx; cx <= max_c.cx; ++cx) {
      nav_cell_coord c{cx, cy};
      if (shape.contains(inv.apply(grid.cell_to_world(c))))
        fn(c);
    }
  }
}

/// @brief Point-in-convex-polygon test (either winding).
bool point_in_convex(const std::vector<vec2>& poly, vec2 p) {
  bool pos = false, neg = false;
  for (size_t i = 0; i < poly.size(); ++i) {
    const vec2 a = poly[i];
    const vec2 b = poly[(i + 1) % poly.size()];
    const float cross = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
    pos = pos || cross > 0.0f;
    neg = neg || cross < 0.0f;
    if (pos && neg)
      return false;
  }
  return true;
}

/// @brief Calls @p fn for every grid cell whose centre lies in the world
///        polygon @p poly (spec/30_tilemaps/DESIGN.md section 5.3).
void for_each_cell_in_polygon(const nav_grid& grid, const std::vector<vec2>& poly,
                              const std::function<void(nav_cell_coord)>& fn) {
  if (poly.size() < 3)
    return;
  rect box{poly[0], poly[0]};
  for (vec2 p : poly) {
    box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y)};
    box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y)};
  }
  nav_cell_coord min_c = grid.world_to_cell(box.min);
  nav_cell_coord max_c = grid.world_to_cell(box.max);
  for (std::int32_t cy = min_c.cy; cy <= max_c.cy; ++cy)
    for (std::int32_t cx = min_c.cx; cx <= max_c.cx; ++cx)
      if (point_in_convex(poly, grid.cell_to_world({cx, cy})))
        fn({cx, cy});
}

/// @brief The tilemaps of @p sc's visible layers with a loaded tileset.
void for_each_baked_tilemap(scene& sc, asset_manager* assets,
    const std::function<void(object&, tilemap_component&, const tileset_asset&)>& fn) {
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    lyr.for_each_descendant([&](object& obj) {
      auto* map = obj.component_as<tilemap_component>();
      if (!map)
        return;
      // A tile sprite on a moving body does not bake into the nav grid
      // (spec/56_scene_grid/DESIGN.md 3.5); a static one blocks as its tiles.
      if (map->tile_sprite())
        if (const auto* rb = obj.find_component("RigidbodyComponent"_key);
            rb && rb->get_as<key_t>("body_type"_key, "Static"_key) != "Static"_key)
          return;
      if (const tileset_asset* ts =
              collision_tileset(*map, assets ? map->resolved_tileset(*assets) : map->cached_tileset()))
        fn(obj, *map, *ts);
    });
  });
}

/// @brief Calls @p fn for each visible `Static` body (blocking) and
///        `nav_terrain_component` of @p sc.
void for_each_static_and_terrain(
    scene& sc, const std::function<void(object&, shaped_component&, bool /*is_blocking*/)>& fn) {
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    lyr.for_each_descendant([&](object& obj) {
      if (auto* rb = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key))) {
        if (rb->get_as<key_t>("body_type"_key, "Static"_key).id == "Static"_key.id)
          fn(obj, *rb, /*is_blocking=*/true);
      }
      if (auto* nt = dynamic_cast<nav_terrain_component*>(obj.find_component("NavTerrainComponent"_key)))
        fn(obj, *nt, /*is_blocking=*/false);
    });
  });
}

/// @brief Grows every cell of @p blocked outward by the agent's radius, on
///        its own level. A ramp keeps the cells beside what lies uphill of it:
///        that is the wall it climbs.
void dilate(nav_grid& grid, const std::vector<nav_cell_coord>& blocked, const nav_bake_params& params) {
  if (params.agent_radius <= 0.0f)
    return;
  const auto radius = static_cast<std::int32_t>(std::ceil(params.agent_radius / params.cell_size));
  for (const nav_cell_coord& c : blocked)
    for (std::int32_t dy = -radius; dy <= radius; ++dy)
      for (std::int32_t dx = -radius; dx <= radius; ++dx)
        if (const nav_cell* cell = grid.find_cell({c.cx + dx, c.cy + dy, c.level});
            !cell || dx * cell->ramp_dx + dy * cell->ramp_dy >= 0)
          grid.mark_blocked({c.cx + dx, c.cy + dy, c.level});
}

/// @brief A map's own level on the scene grid (spec/56_scene_grid 3.4).
std::int32_t map_level_of(const object& obj) {
  auto* map = obj.component_as<tilemap_component>();
  return map ? map->grid_level() : 0;
}

/// @brief One baked grid and its dynamic overlay.
/// @brief One remembered `nav_grid::find_path_3d()` answer
///        (spec/59_main_loop_performance/DESIGN.md section 5.5): the exact
///        query, the grid version it was answered at, and the answer
///        (unreachable included). String pulling depends on the exact
///        endpoints, so only an identical query reuses it.
struct path_memo {
  nav_point start, end;
  float jump_height = 0.0f, jump_distance = 0.0f;
  bool allow_flight = false, allow_drops = false;
  std::uint64_t version = 0;
  std::optional<std::vector<nav_point>> path;
  std::uint64_t last_used = 0;

  bool answers(const path_memo& q) const {
    return version == q.version && start.point == q.start.point && start.level == q.start.level &&
        end.point == q.end.point && end.level == q.end.level && jump_height == q.jump_height &&
        jump_distance == q.jump_distance && allow_flight == q.allow_flight && allow_drops == q.allow_drops;
  }
};

/// Paths a row remembers; the least recently used is replaced.
constexpr std::size_t kPathCacheSize = 32;

struct nav_row {
  std::optional<nav_grid> grid;
  std::vector<path_memo> path_cache;
  std::uint64_t path_clock = 0;
  /// Copy of `grid` the path worker searches (`request_path()`), taken
  /// again only once the grid's version moved; copies share cells.
  std::shared_ptr<const nav_grid> snapshot;
  /// HPA* cache of the snapshots (spec/59_main_loop_performance/DESIGN.md
  /// section 5.6). Touched only by path tasks, which all run on the one
  /// worker thread; shared so a queued task keeps it alive.
  std::shared_ptr<nav_hierarchy> hierarchy = std::make_shared<nav_hierarchy>();
  std::unordered_set<nav_cell_coord, nav_cell_coord_hash> dynamic_blocked_cells;
  std::unordered_map<nav_cell_coord, nav_cell, nav_cell_coord_hash> dynamic_saved_cells;
  /// How many obstacles cover each cell of `dynamic_blocked_cells`.
  std::unordered_map<nav_cell_coord, std::uint32_t, nav_cell_coord_hash> dynamic_refs;
};

/// @brief What one `NavBlockingComponent` blocked when last rasterized, and
///        the inputs it was rasterized from (spec/59_main_loop_performance/
///        DESIGN.md section 5.4): equal inputs next tick mean the same cells.
struct obstacle_memo {
  std::uint64_t inputs = 0;
  std::int32_t row = 0;
  std::vector<nav_cell_coord> cells;
  bool seen = false; ///< visited by the current tick
};

// ── Bake plans (spec/59_main_loop_performance/DESIGN.md section 8) ─────
//
// A bake gathers what it reads from the scene into a plan of plain data on
// the main thread; `execute_bake()` builds the grids from the plan alone,
// so it can run on the navigation worker.

/// @brief A shape in the world: blocks (or costs) the cells it covers.
struct shape_item {
  transform2d world;
  shape2d shape;
  std::int32_t level = 0;
  float multiplier = 1.0f; ///< terrain cost; unused for blocking shapes
};

/// @brief A world polygon on a level.
struct poly_item {
  std::vector<vec2> poly;
  std::int32_t level = 0;
  float multiplier = 1.0f;
};

/// @brief A tile floor or ramp of a level other than the ground's floor.
struct level_item {
  std::vector<vec2> poly;
  std::int32_t level = 0;
  bool ramp = false;
  std::int32_t rise_x = 0, rise_y = 0;
  float low = 0.0f;
};

/// @brief What a vertical-plane bake finds in one depth row.
struct row_geometry {
  std::optional<rect> bounds;
  std::vector<std::vector<vec2>> filled, platforms, walls;
  std::vector<shape_item> blocking, terrain;

  void expand(const rect& r) {
    if (!bounds) {
      bounds = r;
      return;
    }
    bounds->min = {std::min(bounds->min.x, r.min.x), std::min(bounds->min.y, r.min.y)};
    bounds->max = {std::max(bounds->max.x, r.max.x), std::max(bounds->max.y, r.max.y)};
  }
};

rect bounds_of(const std::vector<vec2>& polygon) {
  rect box{polygon[0], polygon[0]};
  for (vec2 p : polygon) {
    box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y)};
    box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y)};
  }
  return box;
}

/// @brief The `Sideview` grid of each depth row of @p sc
///        (spec/55_side_view/DESIGN.md section 3.5).
std::map<std::int32_t, row_geometry> gather_vertical(scene& sc, asset_manager* assets) {
  const float lh = sc.cell_size();
  std::map<std::int32_t, row_geometry> geometry;

  for_each_static_and_terrain(sc, [&](object& obj, shaped_component& comp, bool is_blocking) {
    row_geometry& row = geometry[sc.slice_of(obj)];
    shape_item item{plane_transform(obj, true), local_shape(obj, comp, assets), 0,
        is_blocking ? 1.0f : comp.get_as<float>("cost_multiplier"_key, 1.0f)};
    row.expand(item.world.transform_rect(item.shape.bounds()));
    (is_blocking ? row.blocking : row.terrain).push_back(std::move(item));
  });
  for_each_baked_tilemap(sc, assets, [&](object& obj, tilemap_component& map, const tileset_asset& ts) {
    // Every map's rows (spec/57_one_tilemap_model DESIGN 3.3).
    const transform2d world = map.world_transform(&ts);
    const transform2d plane{world.m00, 0.0f, 0.0f, world.m11, world.tx, -map.grid_elevation(&ts) * lh};
    for (const slice_collision& slice : tilemap_slice_collision(map, ts)) {
      row_geometry& row = geometry[map.row_slice(&ts, slice.row)];
      const auto add = [&](const std::vector<collision_polygon>& from, std::vector<std::vector<vec2>>& to) {
        for (const collision_polygon& poly : from) {
          std::vector<vec2> points;
          for (vec2 p : poly)
            points.push_back(plane.apply(p));
          if (points.size() < 3)
            continue;
          row.expand(bounds_of(points));
          to.push_back(std::move(points));
        }
      };
      add(slice.polygons, row.filled);
      add(slice.platforms, row.platforms);
      add(slice.one_way, row.platforms);
      add(slice.walls, row.walls);
    }
  });
  return geometry;
}

/// @brief The `Sideview` grid of each row of @p geometry; reads no scene.
std::map<std::int32_t, nav_row> execute_vertical(
    const std::map<std::int32_t, row_geometry>& geometry, const nav_bake_params& params) {
  std::map<std::int32_t, nav_row> out;
  const vec2 margin{params.bounds_margin, params.bounds_margin};
  for (const auto& [index, row] : geometry) {
    if (!row.bounds)
      continue;
    nav_grid grid(params.cell_size, nav_mode::sideview);
    const nav_cell_coord lo = grid.world_to_cell(row.bounds->min - margin);
    const nav_cell_coord hi = grid.world_to_cell(row.bounds->max + margin);
    for (std::int32_t cy = lo.cy; cy <= hi.cy; ++cy)
      for (std::int32_t cx = lo.cx; cx <= hi.cx; ++cx)
        grid.mark_open({cx, cy});

    std::vector<nav_cell_coord> blocked;
    const auto block = [&](nav_cell_coord c) {
      grid.mark_blocked(c);
      blocked.push_back(c);
    };
    for (const shape_item& item : row.blocking)
      for_each_cell_in_shape(grid, item.world, item.shape, block);
    for (const auto& poly : row.filled)
      for_each_cell_in_polygon(grid, poly, block);
    // A platform is as thick as one nav cell below its line, so that the
    // cells on it can be stood on.
    for (const auto& poly : row.platforms) {
      const rect box = bounds_of(poly);
      const float line = box.min.y;
      for_each_cell_in_polygon(grid,
          {{box.min.x, line}, {box.max.x, line}, {box.max.x, line + params.cell_size},
              {box.min.x, line + params.cell_size}},
          block);
    }
    dilate(grid, blocked, params);
    for (const auto& poly : row.walls) {
      const rect box = bounds_of(poly);
      const float r = std::max(0.0f, params.agent_radius);
      grid.add_wall({{box.min.x - r, box.min.y}, {box.max.x + r, box.min.y}, {box.max.x + r, box.max.y},
          {box.min.x - r, box.max.y}});
    }
    for (const shape_item& item : row.terrain)
      for_each_cell_in_shape(
          grid, item.world, item.shape, [&](nav_cell_coord c) { grid.apply_terrain_cost(c, item.multiplier); });
    grid.recompute_standable();
    grid.label_regions();
    out[index].grid = std::move(grid);
  }
  return out;
}

/// @brief Appends to @p out the floors of @p map above or below level 0 and
///        its ramps (spec/54_tilemap_levels DESIGN 3.5), for
///        `execute_topdown()` to open. A nav cell belongs to the tile whose
///        cell holds its centre. A floor directly above a ramp is ignored,
///        with one warning.
void gather_levels(std::vector<level_item>& out, const tilemap_component& map, const tileset_asset& ts,
    std::int32_t base) {
  const tile_grid tgrid = map.grid(&ts);
  const transform2d world = map.world_transform(&ts);
  bool warned = false;
  for (const face_ref& at : map.faces()) {
    const std::int32_t level = base + at.level;
    // Level 0's floors are the ground, open within the bounds already.
    if (!is_floor_like(at.face) || (at.face == tile_face::floor && level == 0))
      continue;
    const tile_coord rise = ramp_rise_step(at.face);
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            if (!ids[i])
              continue;
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            // A tile lying on a slope or a low block is no floor up here.
            if (const block_ref b = map.block_at(cell, at.level - 1);
                at.face == tile_face::floor && !b.thin() && b.shape != ramp_shape_id() && shape_of(b).takes_top_tile())
              continue;
            if (at.face == tile_face::floor && is_ramp(map.ramp_at(cell, at.level - 1))) {
              if (!std::exchange(warned, true))
                log_warning(kLogScene, "navigation: a floor directly above a ramp is ignored");
              continue;
            }
            const std::optional<ramp_run> run = map.ramp_run_at(cell, at.level);
            const auto poly = tgrid.cell_polygon(cell);
            std::vector<vec2> world_poly;
            for (const vec2& p : poly)
              world_poly.push_back(world.apply(p));
            out.push_back(level_item{std::move(world_poly), level, run.has_value(), rise.x, rise.y,
                run ? run->low() + static_cast<float>(base) : 0.0f});
          }
        },
        std::nullopt, at);
  }
}

/// @brief How a block rises toward one side, in levels above its own floor.
struct block_slope {
  tile_coord rise;
  float low = 0.0f, high = 1.0f;
};

/// @brief The way a block rises from edge to edge: a whole level, as a Wedge or
///        Stairs do, or a part of one, as a Wedge low; nothing for any other.
std::optional<block_slope> block_rise(const block_shape& shape) {
  if (!shape.walkable || shape.bottom > 0.0f || (shape.covers & kCoversTop))
    return std::nullopt;
  const auto height = [&](float x, float y) { return shape.height_at({x, y}).value_or(-1.0f); };
  for (const tile_coord d : {tile_coord{0, -1}, tile_coord{1, 0}, tile_coord{0, 1}, tile_coord{-1, 0}}) {
    const vec2 up{0.5f + 0.49f * static_cast<float>(d.x), 0.5f + 0.49f * static_cast<float>(d.y)};
    const vec2 down{1.0f - up.x, 1.0f - up.y};
    const vec2 side{0.49f * static_cast<float>(d.y), 0.49f * static_cast<float>(d.x)};
    const float low = height(down.x, down.y);
    const float high = std::min(height(up.x + side.x, up.y + side.y), height(up.x - side.x, up.y - side.y));
    // The whole far edge is high and the near one within a step.
    if (low >= 0.0f && low <= kBlockStepLevels + 1e-3f && high > 0.9f)
      return block_slope{d};
    // Part of a longer ramp: both edges level, the far one a step or more higher.
    constexpr float kLevel = 0.02f;
    const auto is_level = [&](vec2 at) {
      return std::abs(height(at.x + side.x, at.y + side.y) - height(at.x - side.x, at.y - side.y)) < kLevel;
    };
    if (low >= 0.0f && high - low >= kBlockStepLevels && is_level(up) && is_level(down))
      return block_slope{d, low, high};
  }
  return std::nullopt;
}

/// @brief The rising blocks of one level, by cell (x, y).
using slope_map = std::map<std::pair<int32_t, int32_t>, block_slope>;

/// @brief Whether the ramp of blocks through @p cell goes on, in steps a walker
///        takes, from its level's floor to the next level's. @p slopes holds the
///        blocks of its level.
bool reaches_next_level(const slope_map& slopes, tile_coord cell) {
  constexpr float kStep = kBlockStepLevels + 1e-3f;
  const block_slope& own = slopes.at({cell.x, cell.y});
  const auto next = [&](tile_coord from, int32_t way) -> const block_slope* {
    const auto it = slopes.find({from.x + way * own.rise.x, from.y + way * own.rise.y});
    return it != slopes.end() && it->second.rise == own.rise ? &it->second : nullptr;
  };
  tile_coord at = cell;
  for (float high = own.high; high < 1.0f - kStep; at = {at.x + own.rise.x, at.y + own.rise.y}) {
    const block_slope* above = next(at, 1);
    if (!above || std::abs(above->low - high) > kStep || above->high <= high)
      return false;
    high = above->high;
  }
  at = cell;
  for (float low = own.low; low > kStep; at = {at.x - own.rise.x, at.y - own.rise.y}) {
    const block_slope* below = next(at, -1);
    if (!below || std::abs(below->high - low) > kStep || below->low >= low)
      return false;
    low = below->low;
  }
  return true;
}

/// @brief Appends the blocks of @p map: those that lead up a level, alone or in
///        a row, as ramps and
///        the tops of whole ones as floors to @p levels, and what cannot be
///        walked onto to @p blocking (spec/71_block_shapes DESIGN 6.2).
void gather_blocks(std::vector<level_item>& levels, std::vector<poly_item>& blocking, const tilemap_component& map,
    const tileset_asset& ts, std::int32_t base) {
  const tile_grid tgrid = map.grid(&ts);
  const transform2d world = map.world_transform(&ts);
  const auto world_poly = [&](const auto& poly) {
    std::vector<vec2> out;
    for (const vec2& p : poly)
      out.push_back(world.apply(p));
    return out;
  };
  std::set<std::pair<std::int32_t, std::int32_t>> anchors;
  for (const placed_building& b : map.buildings(&ts).all())
    if (const tile_coord chunk = tile_grid::chunk_of(b.at); anchors.insert({chunk.x, chunk.y}).second)
      for (const building_footprint& f : tilemap_chunk_building_collision(map, ts, chunk))
        blocking.push_back({world_poly(f.polygon), base + f.level});
  for (const std::int32_t at : map.block_levels()) {
    const std::int32_t level = base + at;
    slope_map slopes;
    std::vector<std::pair<tile_coord, std::vector<vec2>>> slope_polys;
    for (const tile_coord chunk : map.chunk_coords(std::nullopt, {tile_face::block, at}))
      for (const block_footprint& f : tilemap_chunk_block_collision(map, ts, chunk, at)) {
        const block_shape& shape = *f.shape;
        if (const auto rise = block_rise(shape)) {
          slopes.emplace(std::pair{f.cell.x, f.cell.y}, *rise);
          slope_polys.emplace_back(f.cell, world_poly(f.polygon));
          continue;
        }
        if ((shape.covers & kCoversTop) && level + 1 != 0) {
          // A merged rectangle, or the one cell.
          std::vector<vec2> top = world_poly(f.polygon);
          if (shape.foot.size() != 4)
            top = world_poly(tgrid.cell_polygon(f.cell));
          levels.push_back(level_item{std::move(top), level + 1});
        }
        if (shape.walkable && shape.top <= kBlockStepLevels + 1e-3f)
          continue; // a step
        blocking.push_back({world_poly(f.polygon), level});
      }
    for (auto& [cell, poly] : slope_polys) {
      const block_slope& slope = slopes.at({cell.x, cell.y});
      if (reaches_next_level(slopes, cell))
        levels.push_back(level_item{world_poly(tgrid.cell_polygon(cell)), level, true, slope.rise.x, slope.rise.y,
            static_cast<float>(level) + slope.low});
      else
        blocking.push_back({std::move(poly), level});
    }
  }
}

/// @brief Per-scene baked state. `dynamic_saved_cells` holds exactly the
///        cells `tick()` itself has overridden to blocked because of a
///        `nav_blocking_component` -- see `nav_manager.hpp`'s "Static bake,
///        mutable dynamic overlay" doc comment.
/// A vertical-plane scene has a row per depth; others have one, row 0.
struct scene_nav_state {
  std::map<std::int32_t, nav_row> rows;
  /// Dynamic obstacles by object (`nav_manager::tick()`).
  std::unordered_map<const object*, obstacle_memo> obstacles;
  std::size_t obstacles_rasterized = 0; ///< test introspection
  std::size_t path_cache_hits = 0;      ///< test introspection
  bool vertical = false;
  float level_height = 32.0f;
  float jump_height = 0.0f;
  float jump_distance = 0.0f;

  /// @brief The row at world y @p depth, or null if nothing was baked there.
  nav_row* row(float depth) {
    auto it = rows.find(vertical ? grid_index(depth, level_height) : 0);
    return it == rows.end() ? nullptr : &it->second;
  }
};

} // namespace

/// @brief Main-thread half of a worker task: applies its result.
using nav_completion = std::function<void()>;

/// @brief One queued worker task: a path search or a bake. `run` executes
///        on the worker, reads only what it captured, and returns the
///        completion `collect()` runs on the main thread.
struct nav_task {
  std::uint64_t ticket = 0;
  std::function<nav_completion()> run;
};

/// @brief The navigation worker thread (spec/59_main_loop_performance/
///        DESIGN.md sections 5.7 and 8): runs queued tasks, FIFO. Started
///        on the first task; stopped and joined on destruction.
class nav_worker {
 public:
  ~nav_worker() {
    {
      std::lock_guard lock(mtx_);
      stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable())
      thread_.join();
  }

  void push(nav_task task) {
    {
      std::lock_guard lock(mtx_);
      if (!thread_.joinable())
        thread_ = std::thread([this] { run(); });
      ++pending_;
      queue_.push_back(std::move(task));
    }
    wake_.notify_all();
  }

  /// Completions of the tasks finished since the last call, in order.
  std::vector<std::pair<std::uint64_t, nav_completion>> take_done() {
    std::lock_guard lock(mtx_);
    return std::exchange(done_, {});
  }

  /// Blocks until @p ticket has finished or is no longer queued.
  void wait_for(std::uint64_t ticket) {
    std::unique_lock lock(mtx_);
    finished_.wait(lock, [&] {
      return running_ != ticket &&
          std::none_of(queue_.begin(), queue_.end(), [&](const nav_task& t) { return t.ticket == ticket; });
    });
  }

  /// Drops a queued task; true if one was dropped.
  bool cancel(std::uint64_t ticket) {
    std::lock_guard lock(mtx_);
    auto it = std::find_if(queue_.begin(), queue_.end(), [&](const nav_task& t) { return t.ticket == ticket; });
    if (it == queue_.end())
      return false;
    queue_.erase(it);
    --pending_;
    return true;
  }

  /// Drops every queued task (a running one still finishes).
  /// @return The dropped tickets.
  std::vector<std::uint64_t> cancel_all() {
    std::lock_guard lock(mtx_);
    std::vector<std::uint64_t> dropped;
    for (const nav_task& t : queue_)
      dropped.push_back(t.ticket);
    pending_ -= queue_.size();
    queue_.clear();
    return dropped;
  }

  /// Tasks queued or running.
  std::size_t pending() const {
    std::lock_guard lock(mtx_);
    return pending_;
  }

 private:
  void run() {
    std::unique_lock lock(mtx_);
    while (true) {
      wake_.wait(lock, [&] { return stop_ || !queue_.empty(); });
      if (stop_)
        return;
      nav_task task = std::move(queue_.front());
      queue_.pop_front();
      running_ = task.ticket;
      lock.unlock();
      nav_completion done = task.run();
      // Release what the task captured (a snapshot's shared cells) before
      // the main thread writes the live grid again.
      task.run = nullptr;
      lock.lock();
      running_ = 0;
      --pending_;
      done_.emplace_back(task.ticket, std::move(done));
      finished_.notify_all();
    }
  }

  mutable std::mutex mtx_;
  std::condition_variable wake_, finished_;
  std::deque<nav_task> queue_;
  std::vector<std::pair<std::uint64_t, nav_completion>> done_;
  std::uint64_t running_ = 0;
  std::size_t pending_ = 0;
  bool stop_ = false;
  std::thread thread_;
};

struct nav_manager::impl {
  std::unordered_map<key_t, scene_nav_state, key_t, key_t> scenes;
  path_ticket next_ticket = 1;
  /// Answers collected from the worker, by ticket, until taken.
  std::unordered_map<path_ticket, std::optional<std::vector<nav_point>>> ready;
  /// Tickets answered since the last `tick()`: its `"nav_path_ready"` events.
  std::vector<path_ticket> newly_ready;
  /// Tickets queued or being searched (main-thread view).
  std::unordered_set<path_ticket> in_flight;
  /// Tickets cancelled while running: their answers are discarded.
  std::unordered_set<path_ticket> cancelled;
  /// The latest `bake_async()` ticket of each scene; an older or
  /// superseded bake's result is dropped.
  std::unordered_map<key_t, std::uint64_t, key_t, key_t> pending_bakes;
  /// Scenes whose async bake was installed since the last `tick()`: its
  /// `"nav_baked"` events.
  std::vector<std::string> newly_baked;
  /// Declared last: destroyed (joined) first, while the rest still exists.
  nav_worker worker;

  scene_nav_state* find(key_t name) {
    auto it = scenes.find(name);
    return it == scenes.end() ? nullptr : &it->second;
  }

  /// Applies the results of finished worker tasks: path answers go to
  /// `ready` (and the row's cache), bakes are installed.
  void collect() {
    for (auto& [ticket, done] : worker.take_done()) {
      in_flight.erase(ticket);
      if (cancelled.erase(ticket))
        continue;
      done();
    }
  }

  /// A path answer arrived: cached in its row while the row's grid is the
  /// one it was searched on, kept until taken.
  void deliver_path(path_ticket ticket, path_memo answered, key_t scene, std::int32_t row) {
    if (scene_nav_state* st = find(scene))
      if (auto it = st->rows.find(row); it != st->rows.end())
        remember(it->second, answered);
    ready[ticket] = std::move(answered.path);
    newly_ready.push_back(ticket);
  }

  static void remember(nav_row& row, const path_memo& answered) {
    for (const path_memo& m : row.path_cache)
      if (m.answers(answered))
        return;
    if (row.path_cache.size() < kPathCacheSize) {
      row.path_cache.push_back(answered);
      return;
    }
    *std::min_element(row.path_cache.begin(), row.path_cache.end(),
        [](const path_memo& a, const path_memo& b) { return a.last_used < b.last_used; }) = answered;
  }
};

nav_bake_params nav_bake_params_from_scene(const scene& sc) {
  nav_bake_params params;
  params.cell_size = sc.get_as<float>("nav_grid_cell_size"_key, params.cell_size);
  // The physics plane decides (spec/55 3.5, spec/56_scene_grid 3.6).
  params.mode = sc.vertical_physics() ? nav_mode::sideview : nav_mode::topdown;
  params.jump_height = sc.get_as<float>("nav_jump_height"_key, params.jump_height);
  params.jump_distance = sc.get_as<float>("nav_jump_distance"_key, params.jump_distance);
  params.agent_radius = sc.get_as<float>("nav_agent_radius"_key, params.agent_radius);
  params.bounds_margin = sc.get_as<float>("nav_bounds_margin"_key, params.bounds_margin);
  return params;
}

// ── construction ────────────────────────────────────────────────────────

nav_manager_ptr nav_manager::instantiate(event_manager_ptr events) {
  return std::make_shared<nav_manager>(
      dynamic::instantiate("genie"_key, "__GenieNavManager"_key), std::move(events));
}

nav_manager::nav_manager(dynamic&& base, event_manager_ptr events)
    : dynamic(std::move(base)), events_(std::move(events)), impl_(std::make_unique<impl>()) {}

nav_manager::~nav_manager() = default;

// ── bake() ──────────────────────────────────────────────────────────────

namespace {

/// @brief What a floor-plane bake reads from the scene.
struct topdown_plan {
  rect bounds{};
  std::int32_t top_level = 0;
  float level_cells = 1.0f; ///< a level's height in cells
  std::vector<level_item> levels;
  std::vector<shape_item> blocking_shapes, terrain_shapes;
  std::vector<poly_item> blocking_polys, walls, terrain_polys;
};

/// @brief Everything a bake of one scene needs, as plain data.
struct bake_plan {
  nav_bake_params params;
  bool vertical = false;
  float level_height = 32.0f;
  std::map<std::int32_t, row_geometry> rows; ///< vertical scenes
  std::optional<topdown_plan> topdown;       ///< others; empty: nothing to bake
};

/// @brief Reads what @p sc's bake needs (main thread: it walks the scene).
bake_plan gather_bake(scene& sc, const nav_bake_params& params, asset_manager* assets) {
  bake_plan plan;
  plan.params = params;
  plan.level_height = sc.cell_size();
  if (sc.vertical_physics()) {
    plan.vertical = true;
    plan.rows = gather_vertical(sc, assets);
    return plan;
  }

  // Bounds: the union of every candidate blocking/terrain shape's world
  // AABB, expanded by bounds_margin -- genie's own world extent is
  // effectively unbounded (layer::kWorldExtent), so a grid sized to "the
  // whole world" is never safe (see nav_grid.hpp's own class doc comment).
  std::optional<rect> bounds;
  auto expand_bounds = [&](const rect& r) {
    if (!bounds) {
      bounds = r;
      return;
    }
    bounds->min = {std::min(bounds->min.x, r.min.x), std::min(bounds->min.y, r.min.y)};
    bounds->max = {std::max(bounds->max.x, r.max.x), std::max(bounds->max.y, r.max.y)};
  };
  topdown_plan td;
  td.level_cells = sc.cell_size() / params.cell_size;
  for_each_static_and_terrain(sc, [&](object& obj, shaped_component& comp, bool is_blocking) {
    shape_item item{obj.world_transform(), local_shape(obj, comp, assets), sc.slice_of(obj),
        is_blocking ? 1.0f : comp.get_as<float>("cost_multiplier"_key, 1.0f)};
    expand_bounds(item.world.transform_rect(item.shape.bounds()));
    td.top_level = std::max(td.top_level, item.level);
    (is_blocking ? td.blocking_shapes : td.terrain_shapes).push_back(std::move(item));
  });
  const auto world_polygon = [](const transform2d& world, const collision_polygon& poly) {
    std::vector<vec2> out;
    for (vec2 p : poly)
      out.push_back(world.apply(p));
    return out;
  };
  for_each_baked_tilemap(sc, assets, [&](object& obj, tilemap_component& map, const tileset_asset& ts) {
    const std::int32_t base = map_level_of(obj);
    for (tile_coord chunk : tilemap_level_collision_chunks(map))
      expand_bounds(tilemap_chunk_world_rect(map, chunk));
    for (const face_ref& at : map.filled())
      td.top_level = std::max(td.top_level, base + at.level + (at.face == tile_face::block ? 1 : 0));
    for (const placed_building& b : map.buildings(&ts).all())
      td.top_level = std::max(td.top_level, base + b.level + b.size[2]);
    // Levels: cells of other levels are walkable where a floor or ramp is;
    // ramp cells link a level to the next.
    gather_levels(td.levels, map, ts, base);
    gather_blocks(td.levels, td.blocking_polys, map, ts, base);

    const transform2d world = map.world_transform(&ts);
    // Tile collision (spec/30_tilemaps/DESIGN.md section 5.3): every
    // non-None shape blocks, ramps included (navigation is top-down). Every
    // map's floors block on their own level.
    std::vector<face_ref> floors{face_ref{}};
    for (const face_ref& at : map.faces())
      if (at.face == tile_face::floor && at.level != 0)
        floors.push_back(at);
    for (const face_ref& at : floors)
      for (tile_coord chunk : map.chunk_coords(std::nullopt, at))
        for (const collision_polygon& poly : tilemap_chunk_collision(map, ts, chunk, {}, at))
          td.blocking_polys.push_back({world_polygon(world, poly), base + at.level});

    // Tile walls block the steps across them, not whole cells
    // (spec/53_view_directions/DESIGN.md section 3.7), on their level,
    // grown by the exact agent radius.
    std::set<std::int32_t> wall_levels{0};
    for (const face_ref& at : map.filled())
      if (!is_floor_like(at.face))
        wall_levels.insert(at.level);
    const auto chunks = tilemap_level_collision_chunks(map);
    for (std::int32_t level : wall_levels)
      for (tile_coord chunk : chunks)
        for (const collision_polygon& poly :
            tilemap_chunk_wall_collision(map, ts, chunk, std::max(0.0f, params.agent_radius), level))
          td.walls.push_back({world_polygon(world, poly), base + level});

    // Tile "nav_cost" multipliers, of every level's floors and ramps.
    const tile_grid tgrid = map.grid(&ts);
    std::vector<face_ref> cost_faces{face_ref{}};
    for (const face_ref& at : map.faces())
      if (is_floor_like(at.face) && !at.is_default())
        cost_faces.push_back(at);
    for (const face_ref& at : cost_faces)
      map.for_each_chunk([&](tile_coord chunk, const int32_t* ids) {
        for (int32_t i = 0; i < kTileChunkCells; ++i) {
          if (!ids[i])
            continue;
          auto cost = ts.property(ids[i], "nav_cost");
          if (!cost || !std::holds_alternative<float>(*cost) || std::get<float>(*cost) == 1.0f)
            continue;
          auto poly = tgrid.cell_polygon(
              {chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize});
          std::vector<vec2> world_poly;
          for (const vec2& p : poly)
            world_poly.push_back(world.apply(p));
          td.terrain_polys.push_back({std::move(world_poly), base + at.level, std::get<float>(*cost)});
        }
      }, std::nullopt, at);
  });
  if (!bounds)
    return plan; // nothing to bake
  td.bounds = {bounds->min - vec2{params.bounds_margin, params.bounds_margin},
      bounds->max + vec2{params.bounds_margin, params.bounds_margin}};
  plan.topdown = std::move(td);
  return plan;
}

/// @brief The floor-plane grid of @p td; reads no scene.
nav_grid execute_topdown(const topdown_plan& td, const nav_bake_params& params) {
  nav_grid grid(params.cell_size, params.mode);

  // Pass 1: mark every ground cell within bounds open; then the floors and
  // ramps of the other levels too, before anything blocks them.
  const nav_cell_coord min_c = grid.world_to_cell(td.bounds.min);
  const nav_cell_coord max_c = grid.world_to_cell(td.bounds.max);
  for (std::int32_t cy = min_c.cy; cy <= max_c.cy; ++cy)
    for (std::int32_t cx = min_c.cx; cx <= max_c.cx; ++cx)
      grid.mark_open({cx, cy});
  if (params.mode == nav_mode::topdown)
    // One level of air above the highest, for flying over it.
    grid.set_volume(min_c, max_c, td.top_level + 1, td.level_cells);
  for (const level_item& item : td.levels)
    for_each_cell_in_polygon(grid, item.poly, [&](nav_cell_coord c) {
      c.level = item.level;
      // Level 0 is open within the bounds already.
      if (item.level != 0)
        grid.mark_floor(c);
      if (item.ramp)
        grid.set_ramp(c, item.rise_x, item.rise_y, item.low);
    });

  // Pass 2: block cells covered by Static shapes and tile collision, on
  // their level.
  std::vector<nav_cell_coord> newly_blocked;
  const auto block_on = [&](std::int32_t level) {
    return [&, level](nav_cell_coord c) {
      c.level = level;
      grid.mark_blocked(c);
      newly_blocked.push_back(c);
    };
  };
  for (const shape_item& item : td.blocking_shapes)
    for_each_cell_in_shape(grid, item.world, item.shape, block_on(item.level));
  for (const poly_item& item : td.blocking_polys)
    for_each_cell_in_polygon(grid, item.poly, block_on(item.level));

  // Pass 3: grow every blocked cell outward by agent_radius (Minkowski-sum
  // padding), so a point-based A* still respects agent size. Walls come
  // after, already grown by the exact radius, so a doorway stays open.
  dilate(grid, newly_blocked, params);
  for (const poly_item& item : td.walls)
    grid.add_wall(item.poly, item.level);

  // Pass 4: terrain costs, after blocking, so a cost zone overlapping an
  // obstacle never re-opens it.
  const auto cost_on = [&](const auto& item) {
    return [&grid, &item](nav_cell_coord c) {
      c.level = item.level;
      grid.apply_terrain_cost(c, item.multiplier);
    };
  };
  for (const shape_item& item : td.terrain_shapes)
    for_each_cell_in_shape(grid, item.world, item.shape, cost_on(item));
  for (const poly_item& item : td.terrain_polys)
    for_each_cell_in_polygon(grid, item.poly, cost_on(item));

  if (params.mode == nav_mode::sideview)
    grid.recompute_standable();
  // Unreachable goals answer at once (spec/59_main_loop_performance 5.3).
  grid.label_regions();
  return grid;
}

/// @brief The rows of @p plan's grids; reads no scene (any thread).
std::map<std::int32_t, nav_row> execute_bake(const bake_plan& plan) {
  if (plan.vertical)
    return execute_vertical(plan.rows, plan.params);
  std::map<std::int32_t, nav_row> rows;
  if (plan.topdown)
    rows[0].grid = execute_topdown(*plan.topdown, plan.params);
  return rows;
}

/// @brief @p state replaced by a fresh bake of @p rows (no dynamic overlay:
///        the next `tick()` rasterizes every obstacle again).
void install_bake(scene_nav_state& state, const bake_plan& plan, std::map<std::int32_t, nav_row> rows) {
  state = scene_nav_state{};
  state.vertical = plan.vertical;
  state.level_height = plan.level_height;
  state.rows = std::move(rows);
  state.jump_height = plan.params.jump_height;
  state.jump_distance = plan.params.jump_distance;
}

} // namespace

void nav_manager::bake(scene& sc, const nav_bake_params& params) {
  auto assets = assets_.lock();
  const bake_plan plan = gather_bake(sc, params, assets.get());
  impl_->pending_bakes.erase(scene_key(sc)); // supersedes an async bake
  install_bake(impl_->scenes[scene_key(sc)], plan, execute_bake(plan));
}

std::uint64_t nav_manager::bake_async(scene& sc, const nav_bake_params& params) {
  auto assets = assets_.lock();
  auto plan = std::make_shared<const bake_plan>(gather_bake(sc, params, assets.get()));
  const key_t key = scene_key(sc);
  std::string name = sc.get_as<std::string>("name"_key, "");
  const std::uint64_t ticket = impl_->next_ticket++;
  // Supersedes an earlier async bake of the scene: dropped if still queued,
  // its result ignored if it is running.
  if (auto it = impl_->pending_bakes.find(key); it != impl_->pending_bakes.end())
    cancel_path(it->second);
  impl_->pending_bakes[key] = ticket;
  impl_->in_flight.insert(ticket);
  impl* owner = impl_.get();
  impl_->worker.push(nav_task{ticket, [owner, ticket, key, name = std::move(name), plan]() -> nav_completion {
    auto rows = std::make_shared<std::map<std::int32_t, nav_row>>(execute_bake(*plan));
    return [owner, ticket, key, name, plan, rows] {
      auto it = owner->pending_bakes.find(key);
      if (it == owner->pending_bakes.end() || it->second != ticket)
        return; // superseded by a later bake
      owner->pending_bakes.erase(it);
      install_bake(owner->scenes[key], *plan, std::move(*rows));
      owner->newly_baked.push_back(name);
    };
  }});
  return ticket;
}

void nav_manager::wait_bake(std::uint64_t ticket) {
  impl_->worker.wait_for(ticket);
  impl_->collect();
}

bool nav_manager::bake_pending(scene& sc) const {
  impl_->collect();
  return impl_->pending_bakes.count(scene_key(sc)) != 0;
}

// ── tick() ──────────────────────────────────────────────────────────────

void nav_manager::release_scene_state() {
  // Queued searches are dropped; a running one's answer is discarded.
  for (std::uint64_t dropped : impl_->worker.cancel_all())
    impl_->in_flight.erase(dropped);
  impl_->pending_bakes.clear();
  impl_->newly_baked.clear();
  impl_->cancelled.insert(impl_->in_flight.begin(), impl_->in_flight.end());
  impl_->in_flight.clear();
  impl_->ready.clear();
  impl_->newly_ready.clear();
  impl_->scenes.clear();
}

namespace {

std::uint64_t memo_mix(std::uint64_t h, std::uint64_t v) {
  return (h ^ v) * 1099511628211ull;
}

std::uint64_t memo_float(float f) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &f, sizeof bits);
  return bits;
}

/// @brief Changed-cell bounds, in world units, for `"nav_grid_changed"`.
struct changed_bounds {
  bool any = false;
  rect area{};
  void add(const rect& r) {
    if (!any) {
      area = r;
      any = true;
      return;
    }
    area.min = {std::min(area.min.x, r.min.x), std::min(area.min.y, r.min.y)};
    area.max = {std::max(area.max.x, r.max.x), std::max(area.max.y, r.max.y)};
  }
};

/// @brief One more obstacle covers @p c: the first blocks it, saving the
///        baked state to restore.
void add_obstacle_ref(nav_row& row, nav_cell_coord c, changed_bounds& changed) {
  if (row.dynamic_refs[c]++ > 0)
    return;
  row.dynamic_blocked_cells.insert(c);
  if (const nav_cell* saved = row.grid->find_cell(c); saved && saved->walkable) {
    row.dynamic_saved_cells[c] = *saved;
    row.grid->mark_blocked(c);
  }
  changed.add(row.grid->cell_rect(c));
}

/// @brief One obstacle fewer covers @p c: the last restores it.
void release_obstacle_ref(nav_row& row, nav_cell_coord c, changed_bounds& changed) {
  auto ref = row.dynamic_refs.find(c);
  if (ref == row.dynamic_refs.end() || --ref->second > 0)
    return;
  row.dynamic_refs.erase(ref);
  row.dynamic_blocked_cells.erase(c);
  if (auto it = row.dynamic_saved_cells.find(c); it != row.dynamic_saved_cells.end()) {
    row.grid->set_cell_state(c, it->second);
    row.dynamic_saved_cells.erase(it);
  }
  changed.add(row.grid->cell_rect(c));
}

} // namespace

void nav_manager::tick(scene& sc) {
  // Answers of asynchronous requests (any scene), announced on the main
  // thread.
  impl_->collect();
  if (!impl_->newly_ready.empty() && events_) {
    for (path_ticket ticket : std::exchange(impl_->newly_ready, {})) {
      auto it = impl_->ready.find(ticket);
      const bool found = it != impl_->ready.end() && it->second.has_value();
      events_->send("nav_path_ready"_key, key_t{},
          dynamic_ptr{key_t{0U}, {{"ticket"_key, field{static_cast<std::int32_t>(ticket)}}, {"found"_key, field{found}}}});
    }
    events_->dispatch({"nav_path_ready"_key});
  }
  impl_->newly_ready.clear();
  if (!impl_->newly_baked.empty() && events_) {
    for (std::string& baked : std::exchange(impl_->newly_baked, {}))
      events_->send("nav_baked"_key, key_t{}, dynamic_ptr{key_t{0U}, {{"scene"_key, field{std::move(baked)}}}});
    events_->dispatch({"nav_baked"_key});
  }
  impl_->newly_baked.clear();

  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state || state->rows.empty())
    return;

  // Each obstacle is re-rasterized only when its inputs changed
  // (spec/59_main_loop_performance/DESIGN.md section 5.4); cells carry a
  // count of the obstacles covering them.
  for (auto& [obj, memo] : state->obstacles)
    memo.seen = false;
  std::map<std::int32_t, changed_bounds> changed;
  sc.for_each_component<nav_blocking_component>(
      "NavBlockingComponent"_key, [&](layer&, object& obj, nav_blocking_component& nb) {
        if (!nb.blocking())
          return;
        const std::int32_t index = state->vertical ? sc.slice_of(obj) : 0;
        auto it = state->rows.find(index);
        if (it == state->rows.end())
          return;
        const transform2d world =
            state->vertical ? plane_transform(obj, true) : obj.world_transform();
        const std::int32_t level = state->vertical ? 0 : sc.slice_of(obj);
        std::uint64_t inputs = 1469598103934665603ull;
        inputs = memo_mix(inputs, static_cast<std::uint32_t>(index));
        inputs = memo_mix(inputs, static_cast<std::uint32_t>(level));
        for (float f : {world.m00, world.m01, world.m10, world.m11, world.tx, world.ty})
          inputs = memo_mix(inputs, memo_float(f));
        inputs = memo_mix(inputs, nb.shape_revision());
        inputs = memo_mix(inputs, reinterpret_cast<std::uintptr_t>(&nb));

        obstacle_memo& memo = state->obstacles[&obj];
        memo.seen = true;
        if (!memo.cells.empty() || memo.inputs != 0) {
          if (memo.inputs == inputs && memo.row == index)
            return; // unchanged: same cells
          if (auto old_row = state->rows.find(memo.row); old_row != state->rows.end())
            for (const nav_cell_coord& c : memo.cells)
              release_obstacle_ref(old_row->second, c, changed[memo.row]);
        }
        memo.inputs = inputs;
        memo.row = index;
        memo.cells.clear();
        for_each_cell_in_shape(*it->second.grid, world, nb.shape(), [&](nav_cell_coord c) {
          c.level = level;
          memo.cells.push_back(c);
        });
        for (const nav_cell_coord& c : memo.cells)
          add_obstacle_ref(it->second, c, changed[index]);
        ++state->obstacles_rasterized;
      });

  // Obstacles gone, hidden or no longer blocking free their cells.
  for (auto it = state->obstacles.begin(); it != state->obstacles.end();) {
    if (it->second.seen) {
      ++it;
      continue;
    }
    if (auto row = state->rows.find(it->second.row); row != state->rows.end())
      for (const nav_cell_coord& c : it->second.cells)
        release_obstacle_ref(row->second, c, changed[it->second.row]);
    it = state->obstacles.erase(it);
  }

  changed_bounds all;
  for (const auto& [index, bounds] : changed)
    if (bounds.any)
      all.add(bounds.area);
  if (all.any && events_) {
    // The changed cells' bounds (D4), so an agent whose path avoids them
    // can keep it.
    events_->send("nav_grid_changed"_key, key_t{},
        dynamic_ptr{key_t{0U}, {{"min_x"_key, field{all.area.min.x}}, {"min_y"_key, field{all.area.min.y}},
                                   {"max_x"_key, field{all.area.max.x}}, {"max_y"_key, field{all.area.max.y}}}});
    // Dispatched right here, same reasoning as physics_manager's own
    // publish_contact_events()/notify_trigger_overlap(): dispatch() is
    // caller-driven and never invoked implicitly by send(), and no other
    // genie call site dispatches this channel, so without this a queued
    // "nav_grid_changed" event would never actually reach a subscriber.
    events_->dispatch({"nav_grid_changed"_key});
  }
}

std::size_t nav_manager::debug_obstacles_rasterized(scene& sc) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  return state ? state->obstacles_rasterized : 0;
}

// ── find_path() / introspection ────────────────────────────────────────

namespace {

/// `row.grid->find_path_3d()` through the row's path cache.
std::optional<std::vector<nav_point>> cached_path(nav_row& row, path_memo query, std::size_t& hits) {
  query.version = row.grid->version();
  query.last_used = ++row.path_clock;
  for (path_memo& memo : row.path_cache)
    if (memo.answers(query)) {
      memo.last_used = query.last_used;
      ++hits;
      return memo.path;
    }
  query.path = row.grid->find_path_3d(query.start, query.end, query.jump_height, query.jump_distance,
      query.allow_flight, 32, query.allow_drops);
  if (row.path_cache.size() < kPathCacheSize) {
    row.path_cache.push_back(query);
  } else {
    auto oldest = std::min_element(row.path_cache.begin(), row.path_cache.end(),
        [](const path_memo& a, const path_memo& b) { return a.last_used < b.last_used; });
    *oldest = query;
  }
  return query.path;
}

} // namespace

std::optional<std::vector<vec2>> nav_manager::find_path(
    scene& sc, vec2 start, vec2 end, bool allow_flight, float depth) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  nav_row* row = state ? state->row(depth) : nullptr;
  if (!row)
    return std::nullopt;
  path_memo query;
  query.start = {start, 0};
  query.end = {end, 0};
  query.jump_height = state->jump_height;
  query.jump_distance = state->jump_distance;
  query.allow_flight = allow_flight;
  auto path = cached_path(*row, query, state->path_cache_hits);
  if (!path)
    return std::nullopt;
  std::vector<vec2> out;
  out.reserve(path->size());
  for (const nav_point& p : *path)
    out.push_back(p.point);
  return out;
}

std::optional<std::vector<nav_point>> nav_manager::find_path_3d(
    scene& sc, nav_point start, nav_point end, bool allow_flight, bool allow_drops) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state || state->vertical)
    return std::nullopt;
  nav_row* row = state->row(0.0f);
  if (!row)
    return std::nullopt;
  path_memo query;
  query.start = start;
  query.end = end;
  query.jump_height = state->jump_height;
  query.jump_distance = state->jump_distance;
  query.allow_flight = allow_flight;
  query.allow_drops = allow_drops;
  return cached_path(*row, query, state->path_cache_hits);
}

path_ticket nav_manager::request_path(
    scene& sc, nav_point start, nav_point end, bool allow_flight, bool allow_drops, float depth) {
  scene_nav_state* state = impl_->find(scene_key(sc));
  nav_row* row = state ? state->row(state->vertical ? depth : 0.0f) : nullptr;
  if (!row)
    return 0;
  path_memo query;
  query.start = start;
  query.end = end;
  if (state->vertical) {
    query.start.level = 0;
    query.end.level = 0;
    allow_drops = false;
  }
  query.jump_height = state->jump_height;
  query.jump_distance = state->jump_distance;
  query.allow_flight = allow_flight;
  query.allow_drops = allow_drops;
  query.version = row->grid->version();
  query.last_used = ++row->path_clock;

  const path_ticket ticket = impl_->next_ticket++;
  for (path_memo& memo : row->path_cache)
    if (memo.answers(query)) {
      memo.last_used = query.last_used;
      ++state->path_cache_hits;
      impl_->ready[ticket] = memo.path;
      impl_->newly_ready.push_back(ticket);
      return ticket;
    }
  if (!row->snapshot || row->snapshot->version() != query.version)
    row->snapshot = std::make_shared<const nav_grid>(*row->grid);
  const std::int32_t row_index = state->vertical ? grid_index(depth, state->level_height) : 0;
  impl_->in_flight.insert(ticket);
  impl* owner = impl_.get();
  impl_->worker.push(nav_task{ticket,
      [owner, ticket, grid = row->snapshot, hierarchy = row->hierarchy, query, scene = scene_key(sc),
          row_index]() mutable -> nav_completion {
        // The snapshot is never written: searching it needs no lock.
        nav_grid::cell_search search;
        if (nav_hierarchy::applies(*grid, query.allow_flight))
          search = [&](nav_cell_coord from, nav_cell_coord to) {
            return hierarchy->search(*grid, from, to, query.allow_drops);
          };
        query.path = grid->find_path_3d(query.start, query.end, query.jump_height, query.jump_distance,
            query.allow_flight, 32, query.allow_drops, search);
        return [owner, ticket, query, scene, row_index] { owner->deliver_path(ticket, query, scene, row_index); };
      }});
  return ticket;
}

path_result nav_manager::take_path(path_ticket ticket) {
  impl_->collect();
  path_result out;
  if (auto it = impl_->ready.find(ticket); it != impl_->ready.end()) {
    out.status = path_result::state::ready;
    out.path = std::move(it->second);
    impl_->ready.erase(it);
    return out;
  }
  if (impl_->in_flight.count(ticket))
    out.status = path_result::state::pending;
  return out;
}

path_result nav_manager::wait_path(path_ticket ticket) {
  impl_->worker.wait_for(ticket);
  return take_path(ticket);
}

void nav_manager::cancel_path(path_ticket ticket) {
  if (impl_->ready.erase(ticket) || !impl_->in_flight.erase(ticket))
    return;
  // Queued: dropped now. Running (or answered, not yet collected): its
  // answer is discarded when collected.
  if (!impl_->worker.cancel(ticket))
    impl_->cancelled.insert(ticket);
}

std::size_t nav_manager::debug_pending_paths() const {
  return impl_->worker.pending();
}

std::size_t nav_manager::debug_path_cache_hits(scene& sc) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  return state ? state->path_cache_hits : 0;
}

void nav_manager::for_each_wall(
    scene& sc, const std::function<void(const std::vector<vec2>&, std::optional<float>)>& fn) const {
  const scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state)
    return;
  for (const auto& [index, row] : state->rows) {
    const std::optional<float> depth = state->vertical
        ? std::optional<float>((static_cast<float>(index) + 0.5f) * state->level_height)
        : std::nullopt;
    row.grid->for_each_wall([&](const std::vector<vec2>& polygon) { fn(polygon, depth); });
  }
}

bool nav_manager::debug_is_baked(scene& sc) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  return state && !state->rows.empty();
}

std::size_t nav_manager::debug_cell_count(scene& sc) const {
  std::size_t count = 0;
  if (const scene_nav_state* state = impl_->find(scene_key(sc)))
    for (const auto& [index, row] : state->rows)
      count += row.grid->cell_count();
  return count;
}

bool nav_manager::debug_cell_walkable(scene& sc, vec2 world_point, float depth) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  nav_row* row = state ? state->row(depth) : nullptr;
  return row && row->grid->is_walkable(row->grid->world_to_cell(world_point));
}

bool nav_manager::debug_cell_dynamically_blocked(scene& sc, vec2 world_point, float depth) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  nav_row* row = state ? state->row(depth) : nullptr;
  return row && row->dynamic_blocked_cells.count(row->grid->world_to_cell(world_point)) > 0;
}

void nav_manager::for_each_cell_in_view(scene& sc, const rect& view_bounds,
                                         const std::function<void(const nav_overlay_cell&)>& fn) const {
  scene_nav_state* state = impl_->find(scene_key(sc));
  if (!state)
    return;
  for (const auto& [index, row] : state->rows) {
    std::optional<float> depth;
    if (state->vertical)
      depth = (static_cast<float>(index) + 0.5f) * state->level_height;
    row.grid->for_each_cell([&](nav_cell_coord c, const nav_cell& cell) {
      const rect cell_rect = row.grid->cell_rect(c);
      // Heights are not the view's ground plane: only x bounds a row's cells.
      const bool seen = depth
          ? cell_rect.max.x >= view_bounds.min.x && cell_rect.min.x <= view_bounds.max.x
          : cell_rect.intersects(view_bounds);
      if (!seen)
        return;
      nav_overlay_cell info;
      info.world_rect = cell_rect;
      info.walkable = cell.walkable;
      info.dynamically_blocked = row.dynamic_blocked_cells.count(c) > 0;
      info.terrain_cost = cell.terrain_cost;
      info.depth = depth;
      info.level = c.level;
      info.ramp_dx = cell.ramp_dx;
      info.ramp_dy = cell.ramp_dy;
      fn(info);
    });
  }
}

// ── registration ────────────────────────────────────────────────────────

namespace {

/// A path as scripts read it: `"points"`, an array of {"x", "y", "level"}.
dynamic_ptr points_of(const std::vector<nav_point>& path) {
  dynamic points{key_t{0U}};
  for (std::size_t i = 0; i < path.size(); ++i) {
    dynamic pt;
    pt["x"_key] = path[i].point.x;
    pt["y"_key] = path[i].point.y;
    pt["level"_key] = path[i].level;
    points[i] = std::make_shared<dynamic>(std::move(pt));
  }
  return std::make_shared<dynamic>(std::move(points));
}

} // namespace

void register_nav_manager() {
  auto proto = dynamic_ptr{"__GenieNavManager"_rkey, {}};
  proto->addMethod(
      "bake"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto* sc =
                dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return dynamic{};
            static_cast<nav_manager&>(self).bake(*sc, nav_bake_params_from_scene(*sc));
            return dynamic{};
          },
          attr<DisplayName>("bake"),
          attr<Scriptable>(),
          attr<ScriptUntimed>(), // reading a large map outlasts a callback's budget
          attr<ScriptArgs>(std::vector<std::string>{"scene"}),
          attr<Description>(
              "Rebuilds a scene's navigation grid from scratch using its own nav_* "
              "configuration fields (nav_bake_params_from_scene()), rasterizing every "
              "Static RigidbodyComponent and NavTerrainComponent currently in the scene. "
              "Params: \"scene\" (object).")});
  proto->addMethod(
      "bake_async"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto* sc = dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return dynamic{};
            static_cast<nav_manager&>(self).bake_async(*sc, nav_bake_params_from_scene(*sc));
            return dynamic{};
          },
          attr<DisplayName>("bake_async"),
          attr<Scriptable>(),
          attr<ScriptUntimed>(), // reading a large map outlasts a callback's budget
          attr<ScriptArgs>(std::vector<std::string>{"scene"}),
          attr<Description>("As bake(), but the grid is built on the navigation worker thread, so a "
                            "large scene never stalls a frame. The scene keeps its previous grid (or "
                            "stays unbaked) until a \"nav_baked\" event (\"scene\": its name) says "
                            "the new one is in; bake_pending(scene) is true until then.")});
  proto->addMethod(
      "bake_pending"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            auto* sc = dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            result["pending"_key] = sc && static_cast<nav_manager&>(self).bake_pending(*sc);
            return result;
          },
          attr<DisplayName>("bake_pending"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"scene"}),
          attr<Description>("True while a bake_async() of the scene is still being built.")});
  proto->addMethod(
      "find_path"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["found"_key] = false;
            // Always present: a lone "found" field would reach scripts as a
            // bare bool (single-field results are unwrapped).
            result["points"_key] = std::make_shared<dynamic>(key_t{0U});
            auto* sc =
                dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return result;
            vec2 start{p.as<float>("start_x"_key), p.as<float>("start_y"_key)};
            vec2 end{p.as<float>("end_x"_key), p.as<float>("end_y"_key)};
            bool allow_flight = p.get_as<bool>("allow_flight"_key, false);
            auto& nm = static_cast<nav_manager&>(self);
            std::optional<std::vector<nav_point>> path;
            if (sc->vertical_physics()) {
              if (auto flat = nm.find_path(*sc, start, end, allow_flight, p.get_as<float>("depth"_key, 0.0f))) {
                path.emplace();
                for (vec2 v : *flat)
                  path->push_back({v, 0});
              }
            } else {
              path = nm.find_path_3d(*sc, {start, p.get_as<int32_t>("start_level"_key, 0)},
                  {end, p.get_as<int32_t>("end_level"_key, 0)}, allow_flight,
                  p.get_as<bool>("allow_drops"_key, false));
            }
            result["found"_key] = path.has_value();
            if (path)
              result["points"_key] = points_of(*path);
            return result;
          },
          attr<DisplayName>("find_path"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"scene", "start_x:float", "start_y:float", "end_x:float", "end_y:float"}),
          attr<Description>("Finds a cost-weighted path between two arbitrary world points in a "
                            "scene's already-baked grid. Params: \"scene\" (object), \"start_x\"/"
                            "\"start_y\" (float), \"end_x\"/\"end_y\" (float), \"allow_flight\" (bool, "
                            "optional, default false), \"depth\" (float, optional: the row in a "
                            "vertical-plane scene, whose points are (x, -height)), \"start_level\"/\"end_level\" "
                            "(int, optional, default 0: the levels of the floor plane, joined by ramps; "
                            "with \"allow_flight\" the path flies between levels), \"allow_drops\" (bool, optional, "
                            "default false: walkers may step off a floor's edge to the floor below). "
                            "Returns \"found\" (bool) and, if found, "
                            "\"points\" (array of {\"x\", \"y\", \"level\"}).")});
  proto->addMethod(
      "request_path"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["ticket"_key] = std::int32_t{0};
            auto* sc = dynamic_cast<scene*>(resolve_ref_param(p, "scene"_key).get());
            if (!sc)
              return result;
            const vec2 start{p.as<float>("start_x"_key), p.as<float>("start_y"_key)};
            const vec2 end{p.as<float>("end_x"_key), p.as<float>("end_y"_key)};
            const path_ticket ticket = static_cast<nav_manager&>(self).request_path(*sc,
                {start, p.get_as<int32_t>("start_level"_key, 0)}, {end, p.get_as<int32_t>("end_level"_key, 0)},
                p.get_as<bool>("allow_flight"_key, false), p.get_as<bool>("allow_drops"_key, false),
                p.get_as<float>("depth"_key, 0.0f));
            result["ticket"_key] = static_cast<std::int32_t>(ticket);
            return result;
          },
          attr<DisplayName>("request_path"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"scene", "start_x:float", "start_y:float", "end_x:float", "end_y:float"}),
          attr<Description>("Queues find_path() on the navigation worker thread and returns at once, so a "
                            "long search never stalls a frame. Same params as find_path(). Returns "
                            "\"ticket\" (int, 0 if the scene was never baked). Collect the answer with "
                            "take_path(ticket); a \"nav_path_ready\" event (\"ticket\", \"found\") is "
                            "sent when it arrives. The search sees the grid as it was when requested.")});
  proto->addMethod(
      "take_path"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            const auto ticket = static_cast<path_ticket>(static_cast<std::uint32_t>(p.get_as<int32_t>("ticket"_key, 0)));
            const path_result r = static_cast<nav_manager&>(self).take_path(ticket);
            dynamic result;
            result["status"_key] = std::string{r.status == path_result::state::ready ? "ready"
                    : r.status == path_result::state::pending                  ? "pending"
                                                                                : "unknown"};
            result["found"_key] = r.path.has_value();
            result["points"_key] = r.path ? points_of(*r.path) : std::make_shared<dynamic>(key_t{0U});
            return result;
          },
          attr<DisplayName>("take_path"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"ticket:int"}),
          attr<Description>("The answer to a request_path() ticket. Returns \"status\" (\"pending\", "
                            "\"ready\" or \"unknown\": never issued, already taken or cancelled), and for a "
                            "ready answer \"found\" (bool) and \"points\" (array of {\"x\", \"y\", "
                            "\"level\"}). A ready answer is handed over once.")});
  proto->addMethod(
      "cancel_path"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<nav_manager&>(self).cancel_path(
                static_cast<path_ticket>(static_cast<std::uint32_t>(p.get_as<int32_t>("ticket"_key, 0))));
            return dynamic{};
          },
          attr<DisplayName>("cancel_path"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"ticket:int"}),
          attr<Description>("Drops a request_path() ticket: a queued search is skipped and its answer "
                            "discarded.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Nav Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session navigation-mesh driver: bakes a cost-weighted grid per scene from "
                        "Static RigidbodyComponent/NavTerrainComponent geometry, keeps it in sync with "
                        "NavBlockingComponent dynamic obstacles every tick, and answers find_path() "
                        "queries between arbitrary world points."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
