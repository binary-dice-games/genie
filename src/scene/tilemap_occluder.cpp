// MIT License © 2026 Binary Dice Games
/// @file tilemap_occluder.cpp
/// @brief Tile occluder outlines (spec/50_light_occlusion/DESIGN.md section 3.2).
#include "src/scene/building_index.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/core/hash.hpp"
#include "src/render/occlusion_map.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace bdg::genie {

namespace {

using qpoint = std::pair<int64_t, int64_t>;
using qedge = std::pair<qpoint, qpoint>;

/// Vertices are matched on a 1/16 unit lattice: cell corners of one grid are
/// computed from the same lattice, so shared corners agree far below that.
qpoint quantize(vec2 p) {
  return {std::llround(p.x * 16.0f), std::llround(p.y * 16.0f)};
}

/// @brief Removes vertices lying on the straight line between their
///        neighbours.
void merge_collinear(collision_polygon& poly) {
  bool changed = true;
  while (changed && poly.size() > 3) {
    changed = false;
    for (size_t i = 0; i < poly.size(); ++i) {
      const vec2 prev = poly[(i + poly.size() - 1) % poly.size()];
      const vec2 cur = poly[i];
      const vec2 next = poly[(i + 1) % poly.size()];
      const vec2 d0 = cur - prev;
      const vec2 d1 = next - cur;
      const float cross = d0.x * d1.y - d0.y * d1.x;
      const float dot = d0.x * d1.x + d0.y * d1.y;
      const float scale = std::sqrt((d0.x * d0.x + d0.y * d0.y) * (d1.x * d1.x + d1.y * d1.y));
      if (std::fabs(cross) <= 1e-4f * scale && dot > 0.0f) {
        poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(i));
        changed = true;
        break;
      }
    }
  }
}

/// @brief Whether the block @p b in @p cell on @p level stops light: a colored
///        one, or one with an occluding tile.
bool block_occludes(
    const tilemap_component& map, const tileset_asset& ts, tile_coord cell, int32_t level, const block_ref& b) {
  if (b.color)
    return true;
  for (tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
    if (const int32_t id = map.get_tile(cell, std::nullopt, {side, level}) & kTileIdMask;
        id && ts.occluder(id) != tile_occluder::None)
      return true;
  return false;
}

} // namespace

std::vector<std::pair<tile_coord, uint64_t>> tilemap_occluder_chunks(const tilemap_component& map, int32_t level) {
  std::vector<std::pair<tile_coord, uint64_t>> out;
  if (level == 0) {
    for (const tile_coord chunk : tilemap_collision_chunks(map))
      out.emplace_back(chunk, tilemap_collision_revision(map, chunk));
    return out;
  }
  std::map<std::pair<int32_t, int32_t>, uint64_t> found;
  for (const tile_face face : {tile_face::floor, tile_face::south, tile_face::west, tile_face::north, tile_face::east,
           tile_face::block})
    for (const tile_coord chunk : map.chunk_coords(std::nullopt, {face, level})) {
      uint64_t& stamp = found.try_emplace({chunk.x, chunk.y}, kHashSeed).first->second;
      stamp = hash_combine(hash_combine(stamp, static_cast<uint64_t>(face)), map.chunk_revision(chunk, {face, level}));
    }
  for (const auto& [chunk, stamp] : found)
    out.emplace_back(tile_coord{chunk.first, chunk.second}, stamp);
  return out;
}

tile_occluder_outline tilemap_chunk_occluders(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk, int32_t level) {
  tile_occluder_outline out;
  const tile_grid grid = map.grid(&ts);
  const int32_t x0 = chunk.x * kTileChunkSize;
  const int32_t y0 = chunk.y * kTileChunkSize;

  // Directed clockwise cell edges; an edge met in both directions is shared
  // by two occluding cells and is interior, so it cancels.
  std::set<qedge> edges;
  std::map<qpoint, vec2> position;
  bool any_collision_tile = false;
  const bool blocks = !map.block_levels().empty();
  std::vector<collision_polygon> block_feet;
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
      const tile_coord cell{x0 + lx, y0 + ly};
      const int32_t id = map.get_tile(cell, std::nullopt, {tile_face::floor, level});
      const tile_occluder kind = id ? ts.occluder(id) : tile_occluder::None;
      if (kind == tile_occluder::Collision)
        any_collision_tile = true;
      // A block occludes with its outline: a whole one as a Full tile does
      // (spec/71_block_shapes DESIGN 5.5).
      const block_ref b = blocks ? map.block_at(cell, level) : block_ref{};
      bool full = kind == tile_occluder::Full;
      if (!b.thin() && b.shape != ramp_shape_id() && block_occludes(map, ts, cell, level, b)) {
        const block_shape& shape = shape_of(b);
        if (shape.faces_view) {
          // Like a sprite: its shadow is that of its picture.
        } else if (shape.covers & (kCoversTop | kCoversBottom)) {
          full = true;
        } else if (!full) {
          collision_polygon foot;
          for (const vec2 p : shape.foot)
            foot.push_back({(static_cast<float>(cell.x) + p.x) * grid.cell_size().x,
                (static_cast<float>(cell.y) + p.y) * grid.cell_size().y});
          block_feet.push_back(std::move(foot));
        }
      }
      if (!full)
        continue;
      const tile_polygon pts = grid.cell_polygon({x0 + lx, y0 + ly});
      for (size_t i = 0; i < pts.size(); ++i) {
        const vec2 a = pts[i];
        const vec2 b = pts[(i + 1) % pts.size()];
        const qedge e{quantize(a), quantize(b)};
        position.emplace(e.first, a);
        position.emplace(e.second, b);
        const qedge reversed{e.second, e.first};
        if (auto it = edges.find(reversed); it != edges.end())
          edges.erase(it);
        else
          edges.insert(e);
      }
    }

  // Chain the remaining edges into closed loops.
  std::multimap<qpoint, qpoint> outgoing;
  for (const qedge& e : edges)
    outgoing.emplace(e.first, e.second);
  while (!outgoing.empty()) {
    const qpoint start = outgoing.begin()->first;
    collision_polygon loop;
    qpoint at = start;
    do {
      auto it = outgoing.find(at);
      if (it == outgoing.end())
        break; // cannot happen for cancelled closed cells; drop a broken chain
      loop.push_back(position[at]);
      at = it->second;
      outgoing.erase(it);
    } while (at != start);
    merge_collinear(loop);
    if (loop.size() >= 3)
      out.loops.push_back(std::move(loop));
  }

  if (any_collision_tile) {
    auto collision = tilemap_chunk_collision(
        map, ts, chunk, [&](int32_t id) { return ts.occluder(id) == tile_occluder::Collision; },
        {tile_face::floor, level});
    out.shapes = std::move(collision);
  }
  out.shapes.insert(out.shapes.end(), block_feet.begin(), block_feet.end());
  // A building occludes where it is solid, if its tile says so.
  const building_index& buildings = map.buildings(&ts);
  if (const building_index::chunk_part* part = buildings.in_chunk(chunk))
    for (const uint32_t i : part->buildings) {
      const placed_building& b = buildings.all()[i];
      if (ts.occluder(b.tile) == tile_occluder::None)
        continue;
      for (const auto& r : b.solid_rects(0)) {
        const rect from = grid.cell_bounds({r[0], r[1]}), to = grid.cell_bounds({r[2] - 1, r[3] - 1});
        out.shapes.push_back({from.min, {to.max.x, from.min.y}, to.max, {from.min.x, to.max.y}});
      }
    }
  const vec2 size = grid.cell_size();
  const auto solid = [&](int32_t id) { return ts.occluder(id) != tile_occluder::None; };
  for (const wall_line_run& run : tilemap_wall_runs(map, chunk, solid, level, [](const block_ref& b) {
         return b.color ? std::optional<bool>{true} : std::nullopt;
       })) {
    if (run.along_x) {
      const float y = static_cast<float>(y0 + run.line) * size.y;
      out.walls.push_back({vec2{static_cast<float>(x0 + run.start) * size.x, y},
          vec2{static_cast<float>(x0 + run.end) * size.x, y}});
    } else {
      const float x = static_cast<float>(x0 + run.line) * size.x;
      out.walls.push_back({vec2{x, static_cast<float>(y0 + run.start) * size.y},
          vec2{x, static_cast<float>(y0 + run.end) * size.y}});
    }
  }
  return out;
}

} // namespace bdg::genie
