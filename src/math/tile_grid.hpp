// MIT License © 2026 Binary Dice Games
/**
 * @file tile_grid.hpp
 * @brief genie::tile_grid -- cell, vertex and world geometry of a tile grid
 *        (spec/30_tilemaps/DESIGN.md section 3.1).
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace bdg::genie {

/// @brief Integer cell coordinates `(x, y)`.
struct tile_coord {
  int32_t x = 0;
  int32_t y = 0;
  friend bool operator==(const tile_coord&, const tile_coord&) = default;
};

/// @brief Vertices (and edges) of a cell.
inline constexpr int kTileVertices = 4;

/// @brief One cell's outline, clockwise (TL, TR, BR, BL), in the same order
///        as `tile_grid::vertex_ids()`.
using tile_polygon = std::array<vec2, kTileVertices>;

/// @brief Canonical vertex ids of one cell, in vertex order. Cells sharing a
///        vertex get the same id for it.
using tile_vertices = std::array<int64_t, kTileVertices>;

/// @brief Edge length, in cells, of one tile chunk (DESIGN 3.3).
inline constexpr int32_t kTileChunkSize = 16;

/// @brief Floor division (rounds toward negative infinity).
inline int32_t floor_div(int32_t a, int32_t b) {
  int32_t q = a / b;
  return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

/**
 * @brief Geometry of one tile grid in its local (tilemap object) space.
 *
 * Local space is +x right, +y down. Cell `(x, y)` covers
 * `[x*w, (x+1)*w) x [y*h, (y+1)*h)`. How the grid looks on screen (turned,
 * from the side, isometric) is the view's business (`view_2d`).
 */
class tile_grid {
 public:
  tile_grid() = default;

  /// @param cell_size  Cell size in local units (both > 0).
  explicit tile_grid(vec2 cell_size) : size_(cell_size) {}

  vec2 cell_size() const {
    return size_;
  }

  /// @brief Outline of @p c, clockwise, in vertex order.
  tile_polygon cell_polygon(tile_coord c) const {
    const rect r = cell_bounds(c);
    return {r.min, vec2{r.max.x, r.min.y}, r.max, vec2{r.min.x, r.max.y}};
  }

  /// @brief The rectangle of @p c.
  rect cell_bounds(tile_coord c) const {
    return {{static_cast<float>(c.x) * size_.x, static_cast<float>(c.y) * size_.y},
        {static_cast<float>(c.x + 1) * size_.x, static_cast<float>(c.y + 1) * size_.y}};
  }

  /// @brief Centre of @p c.
  vec2 cell_centre(tile_coord c) const {
    rect r = cell_bounds(c);
    return {(r.min.x + r.max.x) * 0.5f, (r.min.y + r.max.y) * 0.5f};
  }

  /// @brief The cell containing local point @p p.
  tile_coord local_to_cell(vec2 p) const {
    return {static_cast<int32_t>(std::floor(p.x / size_.x)), static_cast<int32_t>(std::floor(p.y / size_.y))};
  }

  /// @brief Canonical vertex ids of @p c, in vertex order.
  tile_vertices vertex_ids(tile_coord c) const {
    auto id = [](int32_t x, int32_t y) { return (static_cast<int64_t>(x) << 32) | static_cast<uint32_t>(y); };
    return {id(c.x, c.y), id(c.x + 1, c.y), id(c.x + 1, c.y + 1), id(c.x, c.y + 1)};
  }

  /// @brief The 4 edge-adjacent cells.
  std::array<tile_coord, 4> neighbours(tile_coord c) const {
    return {{{c.x, c.y - 1}, {c.x + 1, c.y}, {c.x, c.y + 1}, {c.x - 1, c.y}}};
  }

  /// @brief The 8 cells sharing at least one vertex with @p c (not @p c
  ///        itself).
  std::vector<tile_coord> touching(tile_coord c) const {
    std::vector<tile_coord> out;
    for (int32_t dy = -1; dy <= 1; ++dy)
      for (int32_t dx = -1; dx <= 1; ++dx)
        if (dx != 0 || dy != 0)
          out.push_back({c.x + dx, c.y + dy});
    return out;
  }

  /// @brief Strict weak order "@p a is drawn before @p b": row by row.
  bool render_before(tile_coord a, tile_coord b) const {
    return a.y != b.y ? a.y < b.y : a.x < b.x;
  }

  /// @brief Sorts @p cells into draw order (`render_before()`).
  void render_order(std::vector<tile_coord>& cells) const {
    std::sort(cells.begin(), cells.end(), [this](tile_coord a, tile_coord b) { return render_before(a, b); });
  }

  /// @brief Cells of a square brush of size @p n centred on @p c (extending
  ///        towards +x/+y for even @p n). @p n < 1 reads as 1.
  std::vector<tile_coord> brush(tile_coord c, int32_t n) const {
    n = std::max<int32_t>(n, 1);
    std::vector<tile_coord> out;
    int32_t start = -(n - 1) / 2;
    for (int32_t dy = 0; dy < n; ++dy)
      for (int32_t dx = 0; dx < n; ++dx)
        out.push_back({c.x + start + dx, c.y + start + dy});
    return out;
  }

  /// @brief Cells from @p a to @p b inclusive, each a neighbour of the
  ///        previous one (4-connected).
  std::vector<tile_coord> line(tile_coord a, tile_coord b) const {
    std::vector<tile_coord> out{a};
    int32_t nx = std::abs(b.x - a.x);
    int32_t ny = std::abs(b.y - a.y);
    int32_t sx = b.x > a.x ? 1 : -1;
    int32_t sy = b.y > a.y ? 1 : -1;
    tile_coord p = a;
    for (int32_t ix = 0, iy = 0; ix < nx || iy < ny;) {
      // Step along whichever axis keeps the walk closest to the line.
      if (iy >= ny || (ix < nx && (1 + 2 * ix) * ny < (1 + 2 * iy) * nx)) {
        p.x += sx;
        ++ix;
      } else {
        p.y += sy;
        ++iy;
      }
      out.push_back(p);
    }
    return out;
  }

  /// @brief Manhattan distance between two cells (grid steps).
  int32_t distance(tile_coord a, tile_coord b) const {
    return std::abs(a.x - b.x) + std::abs(a.y - b.y);
  }

  /// @brief Chunk holding @p c (`kTileChunkSize` cells per side).
  static tile_coord chunk_of(tile_coord c) {
    return {floor_div(c.x, kTileChunkSize), floor_div(c.y, kTileChunkSize)};
  }

  /// @brief Bounding box of every cell of chunk @p chunk.
  rect chunk_bounds(tile_coord chunk) const {
    const tile_coord first{chunk.x * kTileChunkSize, chunk.y * kTileChunkSize};
    return {cell_bounds(first).min, cell_bounds({first.x + kTileChunkSize - 1, first.y + kTileChunkSize - 1}).max};
  }

  /// @brief Whether @p p lies in @p c (its far edges excluded).
  bool contains(tile_coord c, vec2 p) const {
    const rect r = cell_bounds(c);
    return p.x >= r.min.x && p.x < r.max.x && p.y >= r.min.y && p.y < r.max.y;
  }

 private:
  vec2 size_{32.0f, 32.0f};
};

} // namespace bdg::genie
