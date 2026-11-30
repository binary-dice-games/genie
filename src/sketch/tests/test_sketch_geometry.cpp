// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/sketch/sketch_geometry.hpp"

#include <cmath>

using namespace bdg::genie;

namespace {

sketch_shape rect_shape(vec2 origin, vec2 size, float angle = 0.0f) {
  sketch_shape s;
  s.kind = sketch_kind::Rectangle;
  s.origin = origin;
  s.size = size;
  s.angle = angle;
  return s;
}

sketch_shape polygon(std::vector<vec2> pts) {
  sketch_shape s;
  s.kind = sketch_kind::Polygon;
  s.points = std::move(pts);
  s.closed = true;
  return s;
}

sketch_shape ring_cells() {
  sketch_shape s;
  s.kind = sketch_kind::CellShape;
  s.cell_size = 10.0f;
  s.origin = {100, 100};
  for (int y = 0; y < 5; ++y)
    for (int x = 0; x < 5; ++x)
      if (!(x >= 1 && x <= 3 && y >= 1 && y <= 3))
        s.cells.set(x, y, true);
  return s;
}

} // namespace

TEST(SketchGeometryTest, RectangleBoundsAndArea) {
  auto s = rect_shape({10, 20}, {30, 40});
  rect b = shape_bounds(s);
  EXPECT_FLOAT_EQ(b.min.x, 10);
  EXPECT_FLOAT_EQ(b.max.y, 60);
  EXPECT_FLOAT_EQ(shape_area(s), 1200.0f);
  EXPECT_FLOAT_EQ(shape_center(s).x, 25.0f);
}

TEST(SketchGeometryTest, RotatedRectangleContainment) {
  // 100 x 10 bar rotated 90 degrees about its origin stands upright.
  auto s = rect_shape({0, 0}, {100, 10}, 1.57079632679f);
  EXPECT_TRUE(shape_contains(s, {-5, 50}));
  EXPECT_FALSE(shape_contains(s, {50, 5}));
  rect b = shape_bounds(s);
  EXPECT_NEAR(b.min.x, -10.0f, 1e-3f);
  EXPECT_NEAR(b.max.y, 100.0f, 1e-3f);
}

TEST(SketchGeometryTest, EllipseContainment) {
  sketch_shape s;
  s.kind = sketch_kind::Ellipse;
  s.origin = {0, 0};
  s.size = {100, 50};
  EXPECT_TRUE(shape_contains(s, {50, 25}));
  EXPECT_FALSE(shape_contains(s, {2, 2})); // corner of the box, outside the ellipse
  EXPECT_NEAR(shape_area(s), 3.14159265f * 50 * 25, 0.5f);
}

TEST(SketchGeometryTest, ConcavePolygonContainment) {
  // "U" shape.
  auto s = polygon({{0, 0}, {30, 0}, {30, 30}, {20, 30}, {20, 10}, {10, 10}, {10, 30}, {0, 30}});
  EXPECT_TRUE(shape_contains(s, {5, 20}));
  EXPECT_TRUE(shape_contains(s, {25, 20}));
  EXPECT_FALSE(shape_contains(s, {15, 20})); // inside the notch
  EXPECT_TRUE(shape_contains(s, {15, 5}));
}

TEST(SketchGeometryTest, OpenShapesNeverContain) {
  sketch_shape line;
  line.kind = sketch_kind::Line;
  line.points = {{0, 0}, {10, 10}};
  EXPECT_FALSE(shape_contains(line, {5, 5}));
  EXPECT_FLOAT_EQ(shape_area(line), 0.0f);
  EXPECT_NEAR(shape_distance(line, {0, 10}), std::sqrt(50.0f), 1e-4f);

  sketch_shape open_hand;
  open_hand.kind = sketch_kind::Freehand;
  open_hand.points = {{0, 0}, {10, 0}, {10, 10}};
  EXPECT_FALSE(is_area(open_hand));
  open_hand.closed = true;
  EXPECT_TRUE(is_area(open_hand));
}

TEST(SketchGeometryTest, CellShapeRingContainmentAndArea) {
  auto s = ring_cells();
  EXPECT_TRUE(shape_contains(s, {105, 105}));  // painted corner cell
  EXPECT_FALSE(shape_contains(s, {125, 125})); // the hole
  EXPECT_FALSE(shape_contains(s, {99, 105}));
  EXPECT_FLOAT_EQ(shape_area(s), 16.0f * 100.0f);
  rect b = shape_bounds(s);
  EXPECT_FLOAT_EQ(b.min.x, 100);
  EXPECT_FLOAT_EQ(b.max.x, 150);
  EXPECT_EQ(shape_world_rings(s).size(), 2u);
}

TEST(SketchGeometryTest, CellShapeNegativeCells) {
  sketch_shape s;
  s.kind = sketch_kind::CellShape;
  s.cell_size = 16.0f;
  s.cells.set(-1, -1, true);
  EXPECT_TRUE(shape_contains(s, {-8, -8}));
  EXPECT_FALSE(shape_contains(s, {8, 8}));
}

TEST(SketchGeometryTest, SimplifyKeepsEndpointsAndLimit) {
  std::vector<vec2> pts;
  for (int i = 0; i <= 200; ++i)
    pts.push_back({static_cast<float>(i), std::sin(i * 0.2f) * 10.0f});
  auto out = simplify_polyline(pts, 20);
  EXPECT_LE(out.size(), 20u);
  EXPECT_GE(out.size(), 2u);
  EXPECT_FLOAT_EQ(out.front().x, 0.0f);
  EXPECT_FLOAT_EQ(out.back().x, 200.0f);
  EXPECT_EQ(simplify_polyline(pts, 1000).size(), pts.size());
}

TEST(SketchGeometryTest, SamplePointsInsideSpacedAndDeterministic) {
  auto s = ring_cells();
  auto a = sample_points(s, 12, 8.0f, 1.0f, 7);
  auto b = sample_points(s, 12, 8.0f, 1.0f, 7);
  auto c = sample_points(s, 12, 8.0f, 1.0f, 8);
  ASSERT_FALSE(a.empty());
  ASSERT_EQ(a.size(), b.size());
  bool same = true;
  for (std::size_t i = 0; i < a.size(); ++i) {
    EXPECT_TRUE(shape_contains(s, a[i])) << "point in the hole or outside";
    same = same && a[i].x == b[i].x && a[i].y == b[i].y;
    for (std::size_t j = 0; j < i; ++j)
      EXPECT_GE((a[i] - a[j]).length(), 8.0f);
  }
  EXPECT_TRUE(same);
  EXPECT_NE(a[0].x, c[0].x);
}

TEST(SketchGeometryTest, SampleFewerWhenTooSmallAndNothingForOpenShapes) {
  auto s = rect_shape({0, 0}, {10, 10});
  auto pts = sample_points(s, 50, 8.0f, 0.0f, 1);
  EXPECT_LT(pts.size(), 50u);
  EXPECT_FALSE(pts.empty());
  sketch_shape line;
  line.kind = sketch_kind::Line;
  line.points = {{0, 0}, {5, 5}};
  EXPECT_TRUE(sample_points(line, 5, 1.0f, 0.0f, 1).empty());
}

TEST(SketchGeometryTest, SampleRespectsMargin) {
  auto s = rect_shape({0, 0}, {100, 100});
  for (const auto& p : sample_points(s, 30, 1.0f, 20.0f, 3)) {
    EXPECT_GE(p.x, 19.9f);
    EXPECT_LE(p.x, 80.1f);
    EXPECT_GE(p.y, 19.9f);
    EXPECT_LE(p.y, 80.1f);
  }
}

TEST(SketchGeometryTest, IntersectsUsesBounds) {
  auto s = rect_shape({0, 0}, {10, 10});
  EXPECT_TRUE(shape_intersects(s, rect{{5, 5}, {20, 20}}));
  EXPECT_FALSE(shape_intersects(s, rect{{11, 11}, {20, 20}}));
}
