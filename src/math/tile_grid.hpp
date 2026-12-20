// MIT License © 2026 Binary Dice Games
/**
 * @file tile_grid.hpp
 * @brief genie::tile_grid -- cell, vertex and world geometry of an
 *        orthogonal, isometric or hexagonal tile grid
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

/// @brief Shape of a tile grid's cells.
enum class tile_orientation { Orthogonal, Isometric, Hexagonal };

/// @brief Which axis a hexagonal grid staggers: `Y` staggers rows
///        (pointy-top hexagons), `X` staggers columns (flat-top). Odd rows/
///        columns are the shifted ones.
enum class stagger_axis { X, Y };

/// @brief Integer cell coordinates: `(x, y)` on orthogonal/isometric grids,
///        offset `(col, row)` on hexagonal grids.
struct tile_coord {
  int32_t x = 0;
  int32_t y = 0;
  friend bool operator==(const tile_coord&, const tile_coord&) = default;
};

/// @brief Up to six points of one cell's outline, clockwise, in the same
///        order as `tile_grid::vertex_ids()`.
struct tile_polygon {
  std::array<vec2, 6> points{};
  int count = 0;
};

/// @brief Up to six canonical vertex ids of one cell, in vertex order.
///        Cells sharing a vertex get the same id for it.
struct tile_vertices {
  std::array<int64_t, 6> ids{};
  int count = 0;
};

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
 * Local space is +x right, +y down. `cell_size` is a cell's bounding box.
 *
 * - **Orthogonal**: cell `(x, y)` covers `[x*w, (x+1)*w) x [y*h, (y+1)*h)`.
 *   Vertices TL, TR, BR, BL.
 * - **Isometric** (diamond, not staggered): grid lattice point `(u, v)` sits
 *   at `((u - v) * w/2, (u + v) * h/2)`, so cell `(0, 0)`'s top vertex is
 *   the origin. Vertices top, right, bottom, left (the grid-space TL, TR,
 *   BR, BL).
 * - **Hexagonal** (Tiled's staggered layout, odd index shifted):
 *   `hex_side` is the length of the flat edges (vertical sides on pointy-top
 *   `stagger_axis::Y`, horizontal sides on flat-top `stagger_axis::X`).
 *   Six vertices, clockwise from the top (pointy) or top-left (flat).
 */
class tile_grid {
 public:
  tile_grid() = default;

  /// @param orientation  Cell shape.
  /// @param cell_size    Cell bounding box in local units (both > 0).
  /// @param hex_side     Flat edge length (hexagonal only, 0..cell extent).
  /// @param axis         Stagger axis (hexagonal only).
  tile_grid(tile_orientation orientation, vec2 cell_size, float hex_side = 0.0f, stagger_axis axis = stagger_axis::Y)
      : orientation_(orientation), size_(cell_size), hex_side_(hex_side), axis_(axis) {}

  tile_orientation orientation() const {
    return orientation_;
  }
  vec2 cell_size() const {
    return size_;
  }
  float hex_side() const {
    return hex_side_;
  }
  stagger_axis axis() const {
    return axis_;
  }

  /// @brief 4 for orthogonal/isometric cells, 6 for hexagons.
  int vertex_count() const {
    return orientation_ == tile_orientation::Hexagonal ? 6 : 4;
  }

  /// @brief Outline of @p c, clockwise, in vertex order.
  tile_polygon cell_polygon(tile_coord c) const {
    tile_polygon p;
    auto verts = vertex_lattice(c);
    p.count = verts.count;
    for (int i = 0; i < verts.count; ++i)
      p.points[i] = lattice_to_local(verts.pts[i]);
    return p;
  }

  /// @brief Axis-aligned bounding box of @p c.
  rect cell_bounds(tile_coord c) const {
    // The common case, without building the polygon (same arithmetic as
    // `lattice_to_local()`, so the same floats).
    if (orientation_ == tile_orientation::Orthogonal)
      return {{static_cast<float>(c.x) * size_.x, static_cast<float>(c.y) * size_.y},
          {static_cast<float>(c.x + 1) * size_.x, static_cast<float>(c.y + 1) * size_.y}};
    tile_polygon p = cell_polygon(c);
    rect r{p.points[0], p.points[0]};
    for (int i = 1; i < p.count; ++i) {
      r.min.x = std::min(r.min.x, p.points[i].x);
      r.min.y = std::min(r.min.y, p.points[i].y);
      r.max.x = std::max(r.max.x, p.points[i].x);
      r.max.y = std::max(r.max.y, p.points[i].y);
    }
    return r;
  }

  /// @brief Centre of @p c's bounding box.
  vec2 cell_centre(tile_coord c) const {
    rect r = cell_bounds(c);
    return {(r.min.x + r.max.x) * 0.5f, (r.min.y + r.max.y) * 0.5f};
  }

  /// @brief The cell containing local point @p p (boundaries resolve to
  ///        one of the touching cells, deterministically).
  tile_coord local_to_cell(vec2 p) const {
    switch (orientation_) {
    case tile_orientation::Orthogonal:
      return {static_cast<int32_t>(std::floor(p.x / size_.x)), static_cast<int32_t>(std::floor(p.y / size_.y))};
    case tile_orientation::Isometric: {
      float a = p.x / (size_.x * 0.5f);
      float b = p.y / (size_.y * 0.5f);
      return {static_cast<int32_t>(std::floor((a + b) * 0.5f)), static_cast<int32_t>(std::floor((b - a) * 0.5f))};
    }
    case tile_orientation::Hexagonal:
      return hex_local_to_cell(p);
    }
    return {};
  }

  /// @brief Canonical vertex ids of @p c, in vertex order.
  tile_vertices vertex_ids(tile_coord c) const {
    tile_vertices out;
    auto verts = vertex_lattice(c);
    out.count = verts.count;
    for (int i = 0; i < verts.count; ++i)
      out.ids[i] = (static_cast<int64_t>(verts.pts[i].x) << 32) | static_cast<uint32_t>(verts.pts[i].y);
    return out;
  }

  /// @brief Edge-adjacent cells: 4 on orthogonal/isometric grids, 6 on
  ///        hexagonal grids.
  std::vector<tile_coord> neighbours(tile_coord c) const {
    if (orientation_ != tile_orientation::Hexagonal)
      return {{c.x, c.y - 1}, {c.x + 1, c.y}, {c.x, c.y + 1}, {c.x - 1, c.y}};
    std::vector<tile_coord> out;
    for (const auto& d : hex_offsets(c))
      out.push_back({c.x + d[0], c.y + d[1]});
    return out;
  }

  /// @brief Cells sharing at least one vertex with @p c (not @p c itself):
  ///        the 8 surrounding cells on orthogonal/isometric grids, the 6
  ///        neighbours on hexagonal grids.
  std::vector<tile_coord> touching(tile_coord c) const {
    if (orientation_ == tile_orientation::Hexagonal)
      return neighbours(c);
    std::vector<tile_coord> out;
    for (int32_t dy = -1; dy <= 1; ++dy)
      for (int32_t dx = -1; dx <= 1; ++dx)
        if (dx != 0 || dy != 0)
          out.push_back({c.x + dx, c.y + dy});
    return out;
  }

  /// @brief Strict weak order "@p a is drawn before @p b" (back to front):
  ///        orthogonal row by row; isometric by `x + y`, then `x`;
  ///        hexagonal row by row, and on flat-top grids the unshifted
  ///        (even) columns of a row before the shifted ones.
  bool render_before(tile_coord a, tile_coord b) const {
    switch (orientation_) {
    case tile_orientation::Orthogonal:
      return a.y != b.y ? a.y < b.y : a.x < b.x;
    case tile_orientation::Isometric:
      return a.x + a.y != b.x + b.y ? a.x + a.y < b.x + b.y : a.x < b.x;
    case tile_orientation::Hexagonal:
      if (a.y != b.y)
        return a.y < b.y;
      if (axis_ == stagger_axis::X && (a.x & 1) != (b.x & 1))
        return (a.x & 1) == 0;
      return a.x < b.x;
    }
    return false;
  }

  /// @brief Sorts @p cells into draw order (`render_before()`).
  void render_order(std::vector<tile_coord>& cells) const {
    std::sort(cells.begin(), cells.end(), [this](tile_coord a, tile_coord b) { return render_before(a, b); });
  }

  /// @brief Cells of a brush of size @p n centred on @p c: an n x n
  ///        grid-space square on orthogonal/isometric grids (extending
  ///        towards +x/+y for even @p n), every cell within hex distance
  ///        `n - 1` on hexagonal grids. @p n < 1 reads as 1.
  std::vector<tile_coord> brush(tile_coord c, int32_t n) const {
    n = std::max<int32_t>(n, 1);
    std::vector<tile_coord> out;
    if (orientation_ != tile_orientation::Hexagonal) {
      int32_t start = -(n - 1) / 2;
      for (int32_t dy = 0; dy < n; ++dy)
        for (int32_t dx = 0; dx < n; ++dx)
          out.push_back({c.x + start + dx, c.y + start + dy});
      return out;
    }
    int32_t radius = n - 1;
    cube centre = to_cube(c);
    for (int32_t q = -radius; q <= radius; ++q)
      for (int32_t r = std::max(-radius, -q - radius); r <= std::min(radius, -q + radius); ++r)
        out.push_back(from_cube({centre.q + q, centre.r + r, centre.s - q - r}));
    return out;
  }

  /// @brief Cells from @p a to @p b inclusive, each a neighbour of the
  ///        previous one (4-connected on orthogonal/isometric grids,
  ///        6-connected on hexagonal grids).
  std::vector<tile_coord> line(tile_coord a, tile_coord b) const {
    std::vector<tile_coord> out{a};
    if (orientation_ != tile_orientation::Hexagonal) {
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
    cube ca = to_cube(a);
    cube cb = to_cube(b);
    int32_t n = cube_distance(ca, cb);
    for (int32_t i = 1; i <= n; ++i) {
      double t = static_cast<double>(i) / n;
      // A small nudge keeps lerped points off cell boundaries.
      double q = ca.q + (cb.q - ca.q) * t + 1e-6;
      double r = ca.r + (cb.r - ca.r) * t + 1e-6;
      double s = ca.s + (cb.s - ca.s) * t - 2e-6;
      out.push_back(from_cube(cube_round(q, r, s)));
    }
    return out;
  }

  /// @brief Hex distance between two cells (grid steps); the Manhattan
  ///        distance on orthogonal/isometric grids.
  int32_t distance(tile_coord a, tile_coord b) const {
    if (orientation_ != tile_orientation::Hexagonal)
      return std::abs(a.x - b.x) + std::abs(a.y - b.y);
    return cube_distance(to_cube(a), to_cube(b));
  }

  /// @brief Chunk holding @p c (`kTileChunkSize` cells per side).
  static tile_coord chunk_of(tile_coord c) {
    return {floor_div(c.x, kTileChunkSize), floor_div(c.y, kTileChunkSize)};
  }

  /// @brief Bounding box of every cell of chunk @p chunk.
  rect chunk_bounds(tile_coord chunk) const {
    int32_t x0 = chunk.x * kTileChunkSize;
    int32_t y0 = chunk.y * kTileChunkSize;
    int32_t x1 = x0 + kTileChunkSize - 1;
    int32_t y1 = y0 + kTileChunkSize - 1;
    rect r = cell_bounds({x0, y0});
    auto grow = [&r, this](tile_coord c) {
      rect b = cell_bounds(c);
      r.min.x = std::min(r.min.x, b.min.x);
      r.min.y = std::min(r.min.y, b.min.y);
      r.max.x = std::max(r.max.x, b.max.x);
      r.max.y = std::max(r.max.y, b.max.y);
    };
    // The extremes of every orientation lie on the chunk's border cells.
    for (int32_t x = x0; x <= x1; ++x) {
      grow({x, y0});
      grow({x, y1});
    }
    for (int32_t y = y0; y <= y1; ++y) {
      grow({x0, y});
      grow({x1, y});
    }
    return r;
  }

  /// @brief Ray-casting point-in-polygon test of @p p against @p c's
  ///        outline (boundary points may go either way).
  bool contains(tile_coord c, vec2 p) const {
    tile_polygon poly = cell_polygon(c);
    bool inside = false;
    for (int i = 0, j = poly.count - 1; i < poly.count; j = i++) {
      vec2 a = poly.points[i];
      vec2 b = poly.points[j];
      if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
        inside = !inside;
    }
    return inside;
  }

 private:
  struct ipoint {
    int32_t x = 0;
    int32_t y = 0;
  };
  struct lattice {
    std::array<ipoint, 6> pts{};
    int count = 0;
  };
  struct cube {
    int32_t q = 0;
    int32_t r = 0;
    int32_t s = 0;
  };

  /// Integer lattice coordinates of a cell's vertices. Orthogonal/iso: the
  /// grid lattice. Hex pointy-top: x in half-cell-widths, y alternating
  /// "pitch" / "pitch + slant" steps (DESIGN 3.1); flat-top: transposed.
  lattice vertex_lattice(tile_coord c) const {
    lattice l;
    if (orientation_ != tile_orientation::Hexagonal) {
      l.count = 4;
      l.pts = {ipoint{c.x, c.y}, ipoint{c.x + 1, c.y}, ipoint{c.x + 1, c.y + 1}, ipoint{c.x, c.y + 1}};
      return l;
    }
    l.count = 6;
    if (axis_ == stagger_axis::Y) {
      int32_t left = 2 * c.x + (c.y & 1);
      int32_t t = 2 * c.y;
      l.pts = {ipoint{left + 1, t}, ipoint{left + 2, t + 1}, ipoint{left + 2, t + 2},
               ipoint{left + 1, t + 3}, ipoint{left, t + 2}, ipoint{left, t + 1}};
    } else {
      int32_t l0 = 2 * c.x;
      int32_t t = 2 * c.y + (c.x & 1);
      l.pts = {ipoint{l0 + 1, t}, ipoint{l0 + 2, t}, ipoint{l0 + 3, t + 1},
               ipoint{l0 + 2, t + 2}, ipoint{l0 + 1, t + 2}, ipoint{l0, t + 1}};
    }
    return l;
  }

  vec2 lattice_to_local(ipoint p) const {
    float w = size_.x;
    float h = size_.y;
    switch (orientation_) {
    case tile_orientation::Orthogonal:
      return {p.x * w, p.y * h};
    case tile_orientation::Isometric:
      return {(p.x - p.y) * w * 0.5f, (p.x + p.y) * h * 0.5f};
    case tile_orientation::Hexagonal:
      break;
    }
    if (axis_ == stagger_axis::Y) {
      float slant = (h - hex_side_) * 0.5f;
      float pitch = slant + hex_side_;
      int32_t k = floor_div(p.y, 2);
      return {p.x * w * 0.5f, k * pitch + ((p.y - 2 * k) ? slant : 0.0f)};
    }
    float slant = (w - hex_side_) * 0.5f;
    float pitch = slant + hex_side_;
    int32_t k = floor_div(p.x, 2);
    return {k * pitch + ((p.x - 2 * k) ? slant : 0.0f), p.y * h * 0.5f};
  }

  tile_coord hex_local_to_cell(vec2 p) const {
    // Estimate from the stagger pitch, then test the candidates around it.
    tile_coord guess;
    if (axis_ == stagger_axis::Y) {
      float pitch = (size_.y + hex_side_) * 0.5f;
      guess.y = static_cast<int32_t>(std::floor(p.y / pitch));
      guess.x = static_cast<int32_t>(std::floor(p.x / size_.x));
    } else {
      float pitch = (size_.x + hex_side_) * 0.5f;
      guess.x = static_cast<int32_t>(std::floor(p.x / pitch));
      guess.y = static_cast<int32_t>(std::floor(p.y / size_.y));
    }
    tile_coord best = guess;
    float best_d = INFINITY;
    for (int32_t dy = -2; dy <= 2; ++dy)
      for (int32_t dx = -2; dx <= 2; ++dx) {
        tile_coord c{guess.x + dx, guess.y + dy};
        if (contains(c, p))
          return c;
        vec2 d = cell_centre(c) - p;
        float dist = d.x * d.x + d.y * d.y;
        if (dist < best_d) {
          best_d = dist;
          best = c;
        }
      }
    return best;  // On an edge: the nearest centre.
  }

  using offset_list = std::array<std::array<int32_t, 2>, 6>;

  offset_list hex_offsets(tile_coord c) const {
    if (axis_ == stagger_axis::Y) {
      if (c.y & 1)
        return {{{1, 0}, {1, 1}, {0, 1}, {-1, 0}, {0, -1}, {1, -1}}};
      return {{{1, 0}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}}};
    }
    if (c.x & 1)
      return {{{0, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}}};
    return {{{0, -1}, {1, -1}, {1, 0}, {0, 1}, {-1, 0}, {-1, -1}}};
  }

  cube to_cube(tile_coord c) const {
    if (axis_ == stagger_axis::Y) {  // odd-r
      int32_t q = c.x - (c.y - (c.y & 1)) / 2;
      return {q, c.y, -q - c.y};
    }
    int32_t r = c.y - (c.x - (c.x & 1)) / 2;  // odd-q
    return {c.x, r, -c.x - r};
  }

  tile_coord from_cube(cube h) const {
    if (axis_ == stagger_axis::Y)
      return {h.q + (h.r - (h.r & 1)) / 2, h.r};
    return {h.q, h.r + (h.q - (h.q & 1)) / 2};
  }

  static int32_t cube_distance(cube a, cube b) {
    return (std::abs(a.q - b.q) + std::abs(a.r - b.r) + std::abs(a.s - b.s)) / 2;
  }

  static cube cube_round(double q, double r, double s) {
    double rq = std::round(q);
    double rr = std::round(r);
    double rs = std::round(s);
    double dq = std::abs(rq - q);
    double dr = std::abs(rr - r);
    double ds = std::abs(rs - s);
    if (dq > dr && dq > ds)
      rq = -rr - rs;
    else if (dr > ds)
      rr = -rq - rs;
    else
      rs = -rq - rr;
    return {static_cast<int32_t>(rq), static_cast<int32_t>(rr), static_cast<int32_t>(rs)};
  }

  tile_orientation orientation_ = tile_orientation::Orthogonal;
  vec2 size_{32.0f, 32.0f};
  float hex_side_ = 0.0f;
  stagger_axis axis_ = stagger_axis::Y;
};

} // namespace bdg::genie
