// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/tile_grid.hpp"

#include <map>
#include <set>
#include <string>

using bdg::genie::kTileChunkSize;
using bdg::genie::rect;
using bdg::genie::stagger_axis;
using bdg::genie::tile_coord;
using bdg::genie::tile_grid;
using bdg::genie::tile_orientation;
using bdg::genie::vec2;

namespace {

struct named_grid {
  std::string name;
  tile_grid grid;
};

std::vector<named_grid> all_grids() {
  return {
      {"orthogonal", tile_grid{tile_orientation::Orthogonal, {32.0f, 24.0f}}},
      {"isometric", tile_grid{tile_orientation::Isometric, {64.0f, 32.0f}}},
      {"hex_pointy", tile_grid{tile_orientation::Hexagonal, {32.0f, 28.0f}, 14.0f, stagger_axis::Y}},
      {"hex_flat", tile_grid{tile_orientation::Hexagonal, {28.0f, 32.0f}, 14.0f, stagger_axis::X}},
  };
}

bool is_neighbour(const tile_grid& g, tile_coord a, tile_coord b) {
  for (tile_coord n : g.neighbours(a))
    if (n == b)
      return true;
  return false;
}

} // namespace

// ── Cell mapping ─────────────────────────────────────────────────────────────

TEST(TileGrid, CellRoundTrips) {
  for (const auto& [name, g] : all_grids()) {
    for (int32_t y = -20; y < 20; ++y)
      for (int32_t x = -20; x < 20; ++x) {
        tile_coord c{x, y};
        ASSERT_EQ(g.local_to_cell(g.cell_centre(c)), c) << name << " " << x << "," << y;
      }
  }
}

TEST(TileGrid, PointsInsidePolygonMapToCell) {
  for (const auto& [name, g] : all_grids()) {
    for (int32_t y = -3; y < 3; ++y)
      for (int32_t x = -3; x < 3; ++x) {
        tile_coord c{x, y};
        vec2 centre = g.cell_centre(c);
        auto poly = g.cell_polygon(c);
        for (int i = 0; i < poly.count; ++i) {
          // 80% of the way from the centre to each vertex stays inside.
          vec2 p = centre + (poly.points[i] - centre) * 0.8f;
          EXPECT_EQ(g.local_to_cell(p), c) << name;
          EXPECT_TRUE(g.contains(c, p)) << name;
        }
      }
  }
}

TEST(TileGrid, OrthogonalCellBounds) {
  tile_grid g{tile_orientation::Orthogonal, {32.0f, 24.0f}};
  rect r = g.cell_bounds({2, -1});
  EXPECT_FLOAT_EQ(r.min.x, 64.0f);
  EXPECT_FLOAT_EQ(r.min.y, -24.0f);
  EXPECT_FLOAT_EQ(r.max.x, 96.0f);
  EXPECT_FLOAT_EQ(r.max.y, 0.0f);
}

TEST(TileGrid, IsometricOriginIsTopVertexOfCellZero) {
  tile_grid g{tile_orientation::Isometric, {64.0f, 32.0f}};
  auto poly = g.cell_polygon({0, 0});
  ASSERT_EQ(poly.count, 4);
  EXPECT_FLOAT_EQ(poly.points[0].x, 0.0f);   // top
  EXPECT_FLOAT_EQ(poly.points[0].y, 0.0f);
  EXPECT_FLOAT_EQ(poly.points[1].x, 32.0f);  // right
  EXPECT_FLOAT_EQ(poly.points[1].y, 16.0f);
  EXPECT_FLOAT_EQ(poly.points[2].y, 32.0f);  // bottom
}

TEST(TileGrid, HexPolygonMatchesCellSize) {
  for (const auto& [name, g] : all_grids()) {
    if (g.orientation() != tile_orientation::Hexagonal)
      continue;
    rect r = g.cell_bounds({3, 5});
    EXPECT_NEAR(r.max.x - r.min.x, g.cell_size().x, 1e-4f) << name;
    EXPECT_NEAR(r.max.y - r.min.y, g.cell_size().y, 1e-4f) << name;
  }
}

// ── Vertices and neighbours ──────────────────────────────────────────────────

TEST(TileGrid, VertexIdsAreShared) {
  for (const auto& [name, g] : all_grids()) {
    int expected_vertices = g.orientation() == tile_orientation::Hexagonal ? 6 : 4;
    int expected_sharing = g.orientation() == tile_orientation::Hexagonal ? 3 : 4;
    EXPECT_EQ(g.vertex_count(), expected_vertices) << name;
    std::map<int64_t, int> uses;
    for (int32_t y = -6; y < 6; ++y)
      for (int32_t x = -6; x < 6; ++x) {
        auto v = g.vertex_ids({x, y});
        ASSERT_EQ(v.count, expected_vertices);
        std::set<int64_t> distinct(v.ids.begin(), v.ids.begin() + v.count);
        EXPECT_EQ(static_cast<int>(distinct.size()), expected_vertices) << name;
        for (int i = 0; i < v.count; ++i)
          ++uses[v.ids[i]];
      }
    // Every vertex of an interior cell is shared by the expected count.
    auto inner = g.vertex_ids({0, 0});
    for (int i = 0; i < inner.count; ++i)
      EXPECT_EQ(uses[inner.ids[i]], expected_sharing) << name;
  }
}

TEST(TileGrid, SharedVertexIdsHaveSamePosition) {
  for (const auto& [name, g] : all_grids()) {
    std::map<int64_t, vec2> pos;
    for (int32_t y = -4; y < 4; ++y)
      for (int32_t x = -4; x < 4; ++x) {
        auto v = g.vertex_ids({x, y});
        auto p = g.cell_polygon({x, y});
        for (int i = 0; i < v.count; ++i) {
          auto [it, inserted] = pos.emplace(v.ids[i], p.points[i]);
          if (!inserted) {
            EXPECT_NEAR(it->second.x, p.points[i].x, 1e-3f) << name;
            EXPECT_NEAR(it->second.y, p.points[i].y, 1e-3f) << name;
          }
        }
      }
  }
}

TEST(TileGrid, NeighboursAreSymmetric) {
  for (const auto& [name, g] : all_grids()) {
    for (int32_t y = -3; y < 3; ++y)
      for (int32_t x = -3; x < 3; ++x) {
        tile_coord c{x, y};
        auto n = g.neighbours(c);
        EXPECT_EQ(n.size(), g.orientation() == tile_orientation::Hexagonal ? 6u : 4u);
        for (tile_coord o : n)
          EXPECT_TRUE(is_neighbour(g, o, c)) << name;
      }
  }
}

TEST(TileGrid, NeighboursShareAnEdge) {
  for (const auto& [name, g] : all_grids()) {
    tile_coord c{1, 2};
    auto mine = g.vertex_ids(c);
    for (tile_coord o : g.neighbours(c)) {
      auto theirs = g.vertex_ids(o);
      int shared = 0;
      for (int i = 0; i < mine.count; ++i)
        for (int j = 0; j < theirs.count; ++j)
          shared += mine.ids[i] == theirs.ids[j];
      EXPECT_EQ(shared, 2) << name;
    }
  }
}

// ── Draw order ───────────────────────────────────────────────────────────────

TEST(TileGrid, RenderOrderIsBackToFront) {
  for (const auto& [name, g] : all_grids()) {
    std::vector<tile_coord> cells;
    for (int32_t y = -4; y < 4; ++y)
      for (int32_t x = -4; x < 4; ++x)
        cells.push_back({x, y});
    g.render_order(cells);
    // A cell drawn later is never strictly above an overlapping earlier
    // cell: its bounding box bottom is not higher.
    for (size_t i = 0; i < cells.size(); ++i)
      for (size_t j = i + 1; j < cells.size(); ++j) {
        rect a = g.cell_bounds(cells[i]);
        rect b = g.cell_bounds(cells[j]);
        bool overlap = a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y;
        if (overlap) {
          EXPECT_LE(a.max.y, b.max.y + 1e-4f) << name;
        }
      }
  }
}

// ── Brushes and lines ────────────────────────────────────────────────────────

TEST(TileGrid, BrushSizes) {
  for (const auto& [name, g] : all_grids()) {
    for (int32_t n = 1; n <= 4; ++n) {
      auto cells = g.brush({2, 3}, n);
      size_t expected = g.orientation() == tile_orientation::Hexagonal ? static_cast<size_t>(1 + 3 * n * (n - 1))
                                                                       : static_cast<size_t>(n * n);
      EXPECT_EQ(cells.size(), expected) << name << " n=" << n;
      std::set<std::pair<int32_t, int32_t>> distinct;
      for (auto c : cells)
        distinct.insert({c.x, c.y});
      EXPECT_EQ(distinct.size(), cells.size());
      EXPECT_TRUE(distinct.count({2, 3})) << name;
    }
  }
}

TEST(TileGrid, LineHasNoGaps) {
  for (const auto& [name, g] : all_grids()) {
    for (tile_coord end : {tile_coord{7, 3}, tile_coord{-5, 9}, tile_coord{0, -8}, tile_coord{4, 4}}) {
      auto cells = g.line({0, 0}, end);
      ASSERT_FALSE(cells.empty());
      EXPECT_EQ(cells.front(), (tile_coord{0, 0}));
      EXPECT_EQ(cells.back(), end) << name;
      for (size_t i = 1; i < cells.size(); ++i)
        EXPECT_TRUE(is_neighbour(g, cells[i - 1], cells[i])) << name;
    }
  }
}

// ── Chunks ───────────────────────────────────────────────────────────────────

TEST(TileGrid, ChunkOfHandlesNegativeCells) {
  EXPECT_EQ(tile_grid::chunk_of({0, 0}), (tile_coord{0, 0}));
  EXPECT_EQ(tile_grid::chunk_of({15, 16}), (tile_coord{0, 1}));
  EXPECT_EQ(tile_grid::chunk_of({-1, -16}), (tile_coord{-1, -1}));
  EXPECT_EQ(tile_grid::chunk_of({-17, 0}), (tile_coord{-2, 0}));
}

TEST(TileGrid, ChunkBoundsContainTheirCells) {
  for (const auto& [name, g] : all_grids()) {
    for (tile_coord chunk : {tile_coord{0, 0}, tile_coord{-1, 2}}) {
      rect r = g.chunk_bounds(chunk);
      for (int32_t y = 0; y < kTileChunkSize; ++y)
        for (int32_t x = 0; x < kTileChunkSize; ++x) {
          rect b = g.cell_bounds({chunk.x * kTileChunkSize + x, chunk.y * kTileChunkSize + y});
          EXPECT_GE(b.min.x, r.min.x - 1e-3f) << name;
          EXPECT_GE(b.min.y, r.min.y - 1e-3f) << name;
          EXPECT_LE(b.max.x, r.max.x + 1e-3f) << name;
          EXPECT_LE(b.max.y, r.max.y + 1e-3f) << name;
        }
    }
  }
}
