// MIT License © 2026 Binary Dice Games
/// @file tilemap_occluder.cpp
/// @brief Tile occluder outlines (spec/50_light_occlusion/DESIGN.md section 3.2).
#include "src/assets/tileset_asset.hpp"
#include "src/render/occlusion_map.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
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

} // namespace

tile_occluder_outline tilemap_chunk_occluders(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk) {
  tile_occluder_outline out;
  const tile_grid grid = map.grid(&ts);
  const int32_t x0 = chunk.x * kTileChunkSize;
  const int32_t y0 = chunk.y * kTileChunkSize;

  // Directed clockwise cell edges; an edge met in both directions is shared
  // by two occluding cells and is interior, so it cancels.
  std::set<qedge> edges;
  std::map<qpoint, vec2> position;
  bool any_collision_tile = false;
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
      const int32_t id = map.get_tile({x0 + lx, y0 + ly});
      if (!id)
        continue;
      const tile_occluder kind = ts.occluder(id);
      if (kind == tile_occluder::Collision)
        any_collision_tile = true;
      if (kind != tile_occluder::Full)
        continue;
      const tile_polygon cell = grid.cell_polygon({x0 + lx, y0 + ly});
      std::vector<vec2> pts(cell.points.begin(), cell.points.begin() + cell.count);
      if (occlusion::shoelace(pts) < 0.0f)
        std::reverse(pts.begin(), pts.end());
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
        map, ts, chunk, [&](int32_t id) { return ts.occluder(id) == tile_occluder::Collision; });
    out.shapes = std::move(collision);
  }
  if (map.volume() && grid.orientation() == tile_orientation::Orthogonal) {
    const vec2 size = grid.cell_size();
    const auto solid = [&](int32_t id) { return ts.occluder(id) != tile_occluder::None; };
    for (const wall_line_run& run : tilemap_wall_runs(map, chunk, solid)) {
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
  }
  return out;
}

} // namespace bdg::genie
