// MIT License © 2026 Binary Dice Games
/// @file tilemap_collision.cpp
#include "src/scene/tilemap_collision.hpp"

#include "src/assets/tileset_asset.hpp"
#include "src/scene/tilemap_component.hpp"

#include <array>
#include <cmath>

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

} // namespace

std::vector<collision_polygon> tilemap_chunk_collision(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk) {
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
      int32_t id = map.get_tile({x0 + lx, y0 + ly});
      if (!id)
        continue;
      cell_info info;
      info.kind = ts.collision(id);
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

} // namespace bdg::genie
