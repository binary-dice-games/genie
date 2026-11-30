// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/sketch/sketch_cells.hpp"

#include <algorithm>

using bdg::genie::cell_contour;
using bdg::genie::cell_set;
using bdg::genie::contour_signed_area2;

namespace {

void fill_rect(cell_set& s, int x0, int y0, int x1, int y1) {
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x)
      s.set(x, y, true);
}

int count_holes(const std::vector<cell_contour>& cs) {
  return static_cast<int>(std::count_if(cs.begin(), cs.end(), [](const cell_contour& c) { return c.hole; }));
}

} // namespace

TEST(CellSetTest, SetGetAndCount) {
  cell_set s;
  EXPECT_TRUE(s.empty());
  EXPECT_TRUE(s.set(3, -5, true));
  EXPECT_FALSE(s.set(3, -5, true));
  EXPECT_TRUE(s.get(3, -5));
  EXPECT_FALSE(s.get(3, -4));
  EXPECT_EQ(s.count(), 1u);
  EXPECT_TRUE(s.set(3, -5, false));
  EXPECT_TRUE(s.empty());
  EXPECT_TRUE(s.chunks().empty()); // empty chunks are erased
}

TEST(CellSetTest, OutOfRangeIgnored) {
  cell_set s;
  EXPECT_FALSE(s.set(40000, 0, true));
  EXPECT_TRUE(s.empty());
}

TEST(CellSetTest, NegativeCoordinatesAcrossChunks) {
  cell_set s;
  s.set(-1, -1, true);
  s.set(-17, 16, true);
  EXPECT_TRUE(s.get(-1, -1));
  EXPECT_TRUE(s.get(-17, 16));
  EXPECT_FALSE(s.get(-16, 16));
  auto b = s.bounds();
  ASSERT_TRUE(b.has_value());
  EXPECT_EQ(b->x0, -17);
  EXPECT_EQ(b->x1, -1);
  EXPECT_EQ(b->y0, -1);
  EXPECT_EQ(b->y1, 16);
}

TEST(CellSetTest, ChunkRoundTrip) {
  cell_set a;
  fill_rect(a, -20, -3, 40, 5);
  cell_set b;
  for (const auto& c : a.chunks())
    b.set_chunk(c);
  EXPECT_TRUE(a == b);
  EXPECT_EQ(a.count(), b.count());
}

TEST(CellSetTest, RunsMergeAdjacentCells) {
  cell_set s;
  fill_rect(s, 0, 0, 4, 0);
  s.set(7, 0, true);
  auto runs = s.runs();
  ASSERT_EQ(runs.size(), 2u);
  EXPECT_EQ(runs[0].x0, 0);
  EXPECT_EQ(runs[0].x1, 4);
  EXPECT_EQ(runs[1].x0, 7);
}

TEST(CellContourTest, RectangleIsOneOuterRingWithFourCorners) {
  cell_set s;
  fill_rect(s, 0, 0, 3, 1);
  auto cs = s.contours();
  ASSERT_EQ(cs.size(), 1u);
  EXPECT_FALSE(cs[0].hole);
  EXPECT_EQ(cs[0].vertices.size(), 4u);
  EXPECT_EQ(contour_signed_area2(cs[0].vertices), 2 * 4 * 2);
}

TEST(CellContourTest, LShapeHasSixCorners) {
  cell_set s;
  fill_rect(s, 0, 0, 2, 0);
  fill_rect(s, 0, 1, 0, 2);
  auto cs = s.contours();
  ASSERT_EQ(cs.size(), 1u);
  EXPECT_EQ(cs[0].vertices.size(), 6u);
}

TEST(CellContourTest, RingHasOuterAndHole) {
  cell_set s;
  fill_rect(s, 0, 0, 4, 4);
  fill_rect(s, 1, 1, 3, 3);
  for (int y = 1; y <= 3; ++y)
    for (int x = 1; x <= 3; ++x)
      s.set(x, y, false);
  auto cs = s.contours();
  ASSERT_EQ(cs.size(), 2u);
  EXPECT_EQ(count_holes(cs), 1);
  for (const auto& c : cs)
    EXPECT_EQ(c.vertices.size(), 4u);
}

TEST(CellContourTest, TwoIslandsAreTwoOuterRings) {
  cell_set s;
  fill_rect(s, 0, 0, 1, 1);
  fill_rect(s, 5, 5, 6, 6);
  auto cs = s.contours();
  ASSERT_EQ(cs.size(), 2u);
  EXPECT_EQ(count_holes(cs), 0);
}

TEST(CellContourTest, CornerTouchingCellsAreSeparateRings) {
  cell_set s;
  s.set(0, 0, true);
  s.set(1, 1, true);
  auto cs = s.contours();
  ASSERT_EQ(cs.size(), 2u);
  for (const auto& c : cs) {
    EXPECT_FALSE(c.hole);
    EXPECT_EQ(c.vertices.size(), 4u);
  }
}

TEST(CellContourTest, EmptyHasNoContours) {
  EXPECT_TRUE(cell_set{}.contours().empty());
}

TEST(CellFloodFillTest, FillsEnclosedHole) {
  cell_set s;
  fill_rect(s, 0, 0, 4, 4);
  for (int y = 1; y <= 3; ++y)
    for (int x = 1; x <= 3; ++x)
      s.set(x, y, false);
  auto r = s.flood_fill(2, 2, 1000);
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->size(), 9u);
}

TEST(CellFloodFillTest, OpenAreaIsRefused) {
  cell_set s;
  fill_rect(s, 0, 0, 4, 0);
  fill_rect(s, 0, 0, 0, 4);
  fill_rect(s, 0, 4, 4, 4); // "C" open on the right
  EXPECT_FALSE(s.flood_fill(2, 2, 1000).has_value());
}

TEST(CellFloodFillTest, LimitIsEnforced) {
  cell_set s;
  fill_rect(s, 0, 0, 30, 30);
  for (int y = 1; y <= 29; ++y)
    for (int x = 1; x <= 29; ++x)
      s.set(x, y, false);
  EXPECT_FALSE(s.flood_fill(15, 15, 100).has_value());
  EXPECT_TRUE(s.flood_fill(15, 15, 5000).has_value());
}

TEST(CellFloodFillTest, DiagonalGapDoesNotLeak) {
  cell_set s;
  // A diamond of painted cells whose corners only touch: empty inside is
  // still enclosed for 4-connected filling.
  s.set(1, 0, true);
  s.set(0, 1, true);
  s.set(2, 1, true);
  s.set(1, 2, true);
  auto r = s.flood_fill(1, 1, 100);
  ASSERT_TRUE(r.has_value());
  EXPECT_EQ(r->size(), 1u);
}

TEST(CellFloodFillTest, PaintedStartReturnsEmpty) {
  cell_set s;
  s.set(0, 0, true);
  auto r = s.flood_fill(0, 0, 10);
  ASSERT_TRUE(r.has_value());
  EXPECT_TRUE(r->empty());
}
