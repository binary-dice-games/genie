// MIT License © 2026 Binary Dice Games
/// @file tilemap_collision.cpp
#include "src/scene/tilemap_collision.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"

#include <algorithm>
#include <map>
#include <array>
#include <cmath>
#include <optional>
#include <unordered_set>

namespace bdg::genie {

namespace {

struct cell_info {
  tile_collision kind = tile_collision::None;
  float left = 0.0f;   ///< Ramp height at the cell's left edge (0..1).
  float right = 0.0f;  ///< Ramp height at the cell's right edge (0..1).
};

bool nearly(float a, float b) {
  return std::abs(a - b) < 1e-4f;
}

/// @brief The atlas collider of the tile at @p cell as a local-space
///        polygon (a circle as an octagon), placed where the tile image is
///        drawn (`tile_image_rect()`); nothing if the image has no collider.
std::optional<collision_polygon> sprite_collision(
    const tilemap_component& map, const tileset_asset& ts, const tile_grid& grid, tile_coord cell, int32_t id) {
  const atlas_asset* atlas = map.cached_atlas();
  const tile_def* def = ts.tile(id);
  if (!atlas || atlas->state() != bison::key_t{"loaded"} || !def)
    return std::nullopt;
  auto entry = atlas->find_image(tile_frame_image(*def, *atlas, 0.0));
  if (!entry || !entry->collider || entry->pixel_size.x <= 0 || entry->pixel_size.y <= 0)
    return std::nullopt;
  const rect r = tile_image_rect(grid, ts.definition().grid.tile_size, cell, entry->pixel_size);
  const vec2 scale{(r.max.x - r.min.x) / entry->pixel_size.x, (r.max.y - r.min.y) / entry->pixel_size.y};
  auto local = [&](vec2 px) { return vec2{r.min.x + px.x * scale.x, r.min.y + px.y * scale.y}; };
  const atlas_collider& c = *entry->collider;
  if (c.shape == atlas_collider::kind::Box)
    return collision_polygon{local(c.box.min), local({c.box.max.x, c.box.min.y}), local(c.box.max),
        local({c.box.min.x, c.box.max.y})};
  collision_polygon poly;
  for (int i = 0; i < 8; ++i) {
    const float a = static_cast<float>(i) * 0.785398163f; // clockwise with +y down
    poly.push_back(local({c.centre.x + c.radius * std::cos(a), c.centre.y + c.radius * std::sin(a)}));
  }
  return poly;
}

} // namespace

std::vector<collision_polygon> tilemap_chunk_collision(const tilemap_component& map, const tileset_asset& ts,
    tile_coord chunk, const std::function<bool(int32_t tile_id)>& include) {
  return tilemap_chunk_collision(map, ts, chunk, include, face_ref{});
}

std::vector<collision_polygon> tilemap_chunk_collision(const tilemap_component& map, const tileset_asset& ts,
    tile_coord chunk, const std::function<bool(int32_t tile_id)>& include, const face_ref& at_face) {
  std::vector<collision_polygon> out;
  const tile_grid grid = map.grid(&ts);
  const tile_orientation orientation = grid.orientation();
  const int32_t x0 = chunk.x * kTileChunkSize;
  const int32_t y0 = chunk.y * kTileChunkSize;

  // Per-cell collision of this chunk.
  std::array<cell_info, static_cast<size_t>(kTileChunkCells)> cells{};
  bool any = false;
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
      int32_t id = map.get_tile({x0 + lx, y0 + ly}, std::nullopt, at_face);
      if (!id || (include && !include(id)))
        continue;
      cell_info info;
      info.kind = ts.collision(id);
      if (info.kind == tile_collision::Sprite) {
        // The image's own shape, never merged with its neighbours.
        if (auto poly = sprite_collision(map, ts, grid, {x0 + lx, y0 + ly}, id)) {
          out.push_back(std::move(*poly));
          continue;
        }
        info.kind = tile_collision::Full;
      }
      if (info.kind == tile_collision::RampLeft || info.kind == tile_collision::RampRight) {
        if (orientation != tile_orientation::Orthogonal) {
          info.kind = tile_collision::Full;
        } else {
          auto h = ts.ramp_heights(id);
          info.left = info.kind == tile_collision::RampRight ? h[0] : h[1];
          info.right = info.kind == tile_collision::RampRight ? h[1] : h[0];
        }
      }
      any = any || info.kind != tile_collision::None;
      cells[static_cast<size_t>(ly * kTileChunkSize + lx)] = info;
    }
  if (!any)
    return out;
  auto at = [&](int32_t lx, int32_t ly) -> cell_info& {
    return cells[static_cast<size_t>(ly * kTileChunkSize + lx)];
  };

  if (orientation == tile_orientation::Hexagonal) {
    for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
      for (int32_t lx = 0; lx < kTileChunkSize; ++lx)
        if (at(lx, ly).kind == tile_collision::Full) {
          auto poly = grid.cell_polygon({x0 + lx, y0 + ly});
          out.emplace_back(poly.points.begin(), poly.points.begin() + poly.count);
        }
    return out;
  }

  if (orientation == tile_orientation::Isometric) {
    for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
      for (int32_t lx = 0; lx < kTileChunkSize;) {
        if (at(lx, ly).kind != tile_collision::Full) {
          ++lx;
          continue;
        }
        int32_t end = lx;
        while (end + 1 < kTileChunkSize && at(end + 1, ly).kind == tile_collision::Full)
          ++end;
        auto first = grid.cell_polygon({x0 + lx, y0 + ly});
        auto last = grid.cell_polygon({x0 + end, y0 + ly});
        out.push_back({first.points[0], last.points[1], last.points[2], first.points[3]});
        lx = end + 1;
      }
    return out;
  }

  // Orthogonal Full: row runs, merged downward while the span repeats.
  const vec2 size = grid.cell_size();
  std::array<bool, static_cast<size_t>(kTileChunkCells)> used{};
  auto is_full = [&](int32_t lx, int32_t ly) {
    return at(lx, ly).kind == tile_collision::Full && !used[static_cast<size_t>(ly * kTileChunkSize + lx)];
  };
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
      if (!is_full(lx, ly))
        continue;
      int32_t end = lx;
      while (end + 1 < kTileChunkSize && is_full(end + 1, ly))
        ++end;
      int32_t bottom = ly;
      for (;;) {
        int32_t next = bottom + 1;
        if (next >= kTileChunkSize)
          break;
        bool span = true;
        for (int32_t x = lx; x <= end && span; ++x)
          span = is_full(x, next);
        // The span must not continue sideways on the next row, or a later
        // run there would overlap this rectangle's footprint differently.
        if (!span)
          break;
        bottom = next;
      }
      for (int32_t y = ly; y <= bottom; ++y)
        for (int32_t x = lx; x <= end; ++x)
          used[static_cast<size_t>(y * kTileChunkSize + x)] = true;
      const float left = static_cast<float>(x0 + lx) * size.x;
      const float right = static_cast<float>(x0 + end + 1) * size.x;
      const float top = static_cast<float>(y0 + ly) * size.y;
      const float bot = static_cast<float>(y0 + bottom + 1) * size.y;
      out.push_back({{left, top}, {right, top}, {right, bot}, {left, bot}});
      lx = end;
    }

  // Orthogonal ramps: one trapezoid per continuous run in a row.
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize;) {
      const cell_info& start = at(lx, ly);
      if (start.kind != tile_collision::RampLeft && start.kind != tile_collision::RampRight) {
        ++lx;
        continue;
      }
      const float slope = start.right - start.left;
      int32_t end = lx;
      float right_height = start.right;
      while (end + 1 < kTileChunkSize) {
        const cell_info& next = at(end + 1, ly);
        if (next.kind != start.kind || !nearly(next.left, right_height) || !nearly(next.right - next.left, slope))
          break;
        right_height = next.right;
        ++end;
      }
      const float left = static_cast<float>(x0 + lx) * size.x;
      const float right = static_cast<float>(x0 + end + 1) * size.x;
      const float bot = static_cast<float>(y0 + ly + 1) * size.y;
      collision_polygon poly{{left, bot}, {left, bot - start.left * size.y}, {right, bot - right_height * size.y},
          {right, bot}};
      // Drop the zero-height corner of a triangle.
      if (nearly(start.left, 0.0f))
        poly.erase(poly.begin() + 1);
      else if (nearly(right_height, 0.0f))
        poly.erase(poly.begin() + 2);
      if (poly.size() >= 3)
        out.push_back(std::move(poly));
      lx = end + 1;
    }
  return out;
}

std::vector<collision_polygon> tilemap_chunk_wall_collision(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk, float grow, int32_t level) {
  std::vector<collision_polygon> out;
  const tile_grid grid = map.grid(&ts);
  if (grid.orientation() != tile_orientation::Orthogonal)
    return out;
  const vec2 size = grid.cell_size();
  const transform2d world = map.world_transform(&ts);
  // Local units per world unit, along each axis.
  const float sx = std::hypot(world.m00, world.m10);
  const float sy = std::hypot(world.m01, world.m11);
  const vec2 unit{sx > 0.0f ? 1.0f / sx : 1.0f, sy > 0.0f ? 1.0f / sy : 1.0f};
  const float half = std::max(0.0f, map.wall_thickness()) * 0.5f + grow;

  const auto solid = [&](int32_t id) { return ts.collision(id) != tile_collision::None; };
  for (const wall_line_run& run : tilemap_wall_runs(map, chunk, solid, level)) {
    const int32_t x0 = chunk.x * kTileChunkSize, y0 = chunk.y * kTileChunkSize;
    rect r;
    if (run.along_x) {
      const float y = static_cast<float>(y0 + run.line) * size.y;
      r.min = {static_cast<float>(x0 + run.start) * size.x - grow * unit.x, y - half * unit.y};
      r.max = {static_cast<float>(x0 + run.end) * size.x + grow * unit.x, y + half * unit.y};
    } else {
      const float x = static_cast<float>(x0 + run.line) * size.x;
      r.min = {x - half * unit.x, static_cast<float>(y0 + run.start) * size.y - grow * unit.y};
      r.max = {x + half * unit.x, static_cast<float>(y0 + run.end) * size.y + grow * unit.y};
    }
    out.push_back({r.min, {r.max.x, r.min.y}, r.max, {r.min.x, r.max.y}});
  }
  return out;
}

std::vector<collision_polygon> tilemap_chunk_ramp_guards(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk, int32_t level) {
  std::vector<collision_polygon> out;
  const tile_grid grid = map.grid(&ts);
  if (grid.orientation() != tile_orientation::Orthogonal)
    return out;
  const vec2 size = grid.cell_size();
  const transform2d world = map.world_transform(&ts);
  const float sx = std::hypot(world.m00, world.m10);
  const float sy = std::hypot(world.m01, world.m11);
  const vec2 unit{sx > 0.0f ? 1.0f / sx : 1.0f, sy > 0.0f ? 1.0f / sy : 1.0f};
  const float half = std::max(0.0f, map.wall_thickness()) * 0.5f;
  for (tile_face ramp : {tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north, tile_face::ramp_east}) {
    const face_ref at{ramp, level};
    const tile_coord rise = ramp_rise_step(ramp);
    // The two sides are across the rise.
    const tile_coord across{rise.y, rise.x};
    const int32_t x0 = chunk.x * kTileChunkSize, y0 = chunk.y * kTileChunkSize;
    for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
      for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
        const tile_coord c{x0 + lx, y0 + ly};
        if (!(map.get_tile(c, std::nullopt, at) & kTileIdMask))
          continue;
        for (int32_t side : {-1, 1}) {
          const tile_coord next{c.x + across.x * side, c.y + across.y * side};
          if (map.get_tile(next, std::nullopt, at) & kTileIdMask)
            continue; // a parallel ramp: walk across
          rect r;
          if (across.x != 0) { // a north-south ramp: guards on its east and west lines
            const float x = static_cast<float>(side > 0 ? c.x + 1 : c.x) * size.x;
            r.min = {x - half * unit.x, static_cast<float>(c.y) * size.y};
            r.max = {x + half * unit.x, static_cast<float>(c.y + 1) * size.y};
          } else {
            const float y = static_cast<float>(side > 0 ? c.y + 1 : c.y) * size.y;
            r.min = {static_cast<float>(c.x) * size.x, y - half * unit.y};
            r.max = {static_cast<float>(c.x + 1) * size.x, y + half * unit.y};
          }
          out.push_back({r.min, {r.max.x, r.min.y}, r.max, {r.min.x, r.max.y}});
        }
      }
  }
  return out;
}

std::vector<wall_line_run> tilemap_wall_runs(const tilemap_component& map, tile_coord chunk,
    const std::function<bool(int32_t tile_id)>& solid, int32_t level) {
  std::vector<wall_line_run> out;
  for (const bool along_x : {true, false}) {
    // The face on a line's far side and the one on its near side.
    const tile_face before = along_x ? tile_face::south : tile_face::east;
    const tile_face after = along_x ? tile_face::north : tile_face::west;
    for (int32_t line = 0; line <= kTileChunkSize; ++line) {
      auto has = [&](int32_t i, int32_t across, tile_face face) {
        const tile_coord cell{chunk.x * kTileChunkSize + (along_x ? i : across),
            chunk.y * kTileChunkSize + (along_x ? across : i)};
        const int32_t id = map.get_tile(cell, std::nullopt, {face, level}) & kTileIdMask;
        return id != 0 && solid(id);
      };
      int32_t start = -1;
      for (int32_t i = 0; i <= kTileChunkSize; ++i) {
        const bool here = i < kTileChunkSize &&
            ((line > 0 && has(i, line - 1, before)) || (line < kTileChunkSize && has(i, line, after)));
        if (here && start < 0)
          start = i;
        if (here || start < 0)
          continue;
        out.push_back({along_x, line, start, i});
        start = -1;
      }
    }
  }
  return out;
}

std::vector<slice_occluders> tilemap_slice_occluders(const tilemap_component& map, const tileset_asset& ts) {
  std::vector<slice_occluders> out;
  const tile_grid grid = map.grid(&ts);
  if (grid.orientation() != tile_orientation::Orthogonal)
    return out;
  const vec2 size = grid.cell_size();
  std::map<int32_t, std::shared_ptr<tilemap_component>> planes;
  for (const face_ref& at : map.faces()) {
    if (at.face != tile_face::north && at.face != tile_face::south)
      continue;
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            if (!(ids[i] & kTileIdMask))
              continue;
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            std::shared_ptr<tilemap_component>& plane = planes[cell.y];
            if (!plane) {
              plane = bison::dynamic::instantiate<tilemap_component>(
                  bison::key_t{"genie"}, bison::key_t{"TilemapComponent"});
              (*plane)[bison::key_t{"cell_size"}] = std::vector<float>{size.x, size.y};
            }
            plane->set_tiles({{cell.x, -at.level - 1}}, {ids[i]});
          }
        },
        std::nullopt, at);
  }
  for (auto& [row, plane] : planes) {
    slice_occluders slice{row, {}};
    for (tile_coord chunk : plane->chunk_coords())
      slice.outlines.push_back(tilemap_chunk_occluders(*plane, ts, chunk));
    out.push_back(std::move(slice));
  }
  return out;
}

std::vector<slice_collision> tilemap_slice_collision(const tilemap_component& map, const tileset_asset& ts) {
  std::vector<slice_collision> out;
  const tile_grid grid = map.grid(&ts);
  if (grid.orientation() != tile_orientation::Orthogonal)
    return out;
  const vec2 size = grid.cell_size();
  const transform2d world = map.world_transform(&ts);
  const float sy = std::hypot(world.m01, world.m11);
  const float half = std::max(0.0f, map.wall_thickness()) * 0.5f / (sy > 0.0f ? sy : 1.0f);

  // The facing faces of a row are the cells of a planar map in (x, height),
  // so its collision is that of one.
  std::map<int32_t, std::shared_ptr<tilemap_component>> planes;
  std::map<int32_t, slice_collision> rows;
  for (const face_ref& at : map.faces()) {
    if (is_ramp(at.face))
      continue; // ramps are floors of the top-down plane (spec/54)
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            const int32_t id = ids[i] & kTileIdMask;
            if (!id || ts.collision(id) == tile_collision::None)
              continue;
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            const float left = static_cast<float>(cell.x) * size.x, right = left + size.x;
            const float bottom = static_cast<float>(-at.level) * size.y, top = bottom - size.y;
            if (at.face == tile_face::north || at.face == tile_face::south) {
              std::shared_ptr<tilemap_component>& plane = planes[cell.y];
              if (!plane) {
                plane = bison::dynamic::instantiate<tilemap_component>(
                    bison::key_t{"genie"}, bison::key_t{"TilemapComponent"});
                (*plane)[bison::key_t{"cell_size"}] = std::vector<float>{size.x, size.y};
              }
              plane->set_tiles({{cell.x, -at.level - 1}}, {id});
            } else if (at.face == tile_face::floor) {
              // A platform along the top of the floor's height.
              const auto value = ts.property(id, "one_way");
              const bool* one_way = value ? std::get_if<bool>(&*value) : nullptr;
              (one_way && *one_way ? rows[cell.y].one_way : rows[cell.y].platforms)
                  .push_back({{left, bottom - half}, {right, bottom - half}, {right, bottom + half},
                      {left, bottom + half}});
            } else {
              const float x = at.face == tile_face::west ? left : right;
              rows[cell.y].walls.push_back(
                  {{x - half, top}, {x + half, top}, {x + half, bottom}, {x - half, bottom}});
            }
          }
        },
        std::nullopt, at);
  }
  for (auto& [row, plane] : planes) {
    tilemap_component& slice = *plane;
    for (tile_coord chunk : slice.chunk_coords())
      for (collision_polygon& poly : tilemap_chunk_collision(slice, ts, chunk))
        rows[row].polygons.push_back(std::move(poly));
  }
  for (auto& [row, slice] : rows) {
    slice.row = row;
    out.push_back(std::move(slice));
  }
  return out;
}

namespace {

/// @brief Appends @p chunk to @p out unless @p seen already holds it: an
///        O(1) first-seen-order dedup (spec/59_main_loop_performance/
///        DESIGN.md section 4.2; a linear search here made the helpers
///        quadratic in the chunk count).
void append_unique(std::vector<tile_coord>& out, std::unordered_set<uint64_t>& seen, tile_coord chunk) {
  const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(chunk.x)) << 32) |
      static_cast<uint32_t>(chunk.y);
  if (seen.insert(key).second)
    out.push_back(chunk);
}

} // namespace

std::vector<tile_coord> tilemap_collision_chunks(const tilemap_component& map) {
  std::vector<tile_coord> floors = map.chunk_coords();
  if (!map.has_structure())
    return floors;
  std::vector<tile_coord> out;
  std::unordered_set<uint64_t> seen;
  seen.reserve(floors.size() * 2);
  for (tile_coord chunk : floors)
    append_unique(out, seen, chunk);
  for (tile_face face : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
    for (tile_coord chunk : map.chunk_coords(std::nullopt, {face, 0}))
      append_unique(out, seen, chunk);
  return out;
}

std::vector<tile_coord> tilemap_level_collision_chunks(const tilemap_component& map) {
  std::vector<tile_coord> out;
  std::unordered_set<uint64_t> seen;
  for (const face_ref& at : map.faces())
    for (tile_coord chunk : map.chunk_coords(std::nullopt, at))
      append_unique(out, seen, chunk);
  return out;
}

uint64_t tilemap_level_collision_revision(const tilemap_component& map, tile_coord chunk) {
  uint64_t rev = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { rev = (rev ^ v) * 1099511628211ull; };
  for (const face_ref& at : map.faces()) {
    mix(static_cast<uint64_t>(static_cast<uint32_t>(at.level * 16 + static_cast<int32_t>(at.face))));
    mix(map.chunk_revision(chunk, at));
    if (is_ramp(at.face))
      for (tile_coord d : {tile_coord{-1, 0}, tile_coord{1, 0}, tile_coord{0, -1}, tile_coord{0, 1}})
        mix(map.chunk_revision({chunk.x + d.x, chunk.y + d.y}, at));
  }
  return rev;
}

uint64_t tilemap_collision_revision(const tilemap_component& map, tile_coord chunk) {
  uint64_t rev = map.chunk_revision(chunk);
  if (map.has_structure())
    for (tile_face face : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
      rev = rev * 1099511628211ull ^ map.chunk_revision(chunk, {face, 0});
  return rev;
}

} // namespace bdg::genie
