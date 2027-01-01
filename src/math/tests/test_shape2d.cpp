// MIT License © 2026 Binary Dice Games
// Areas and paths (spec/74_shapes/DESIGN.md section 3.1).
#include "src/math/shape2d.hpp"

#include <gtest/gtest.h>

#include <cmath>

using namespace bdg::genie;

namespace {

shape2d box(float w, float h, vec2 at = {}) {
  return shape2d({.kind = shape_kind::box, .offset = at, .width = w, .height = h});
}
shape2d circle(float r, vec2 at = {}) {
  return shape2d({.kind = shape_kind::circle, .offset = at, .radius = r});
}
shape2d with_points(shape_kind kind, std::vector<vec2> points, bool closed = false) {
  return shape2d({.kind = kind, .points = std::move(points), .closed = closed});
}
const std::vector<vec2> kL{{0, 0}, {40, 0}, {40, 10}, {10, 10}, {10, 30}, {0, 30}}; // area 600

void expect_near(vec2 a, vec2 b, float tolerance = 1e-3f) {
  EXPECT_NEAR(a.x, b.x, tolerance);
  EXPECT_NEAR(a.y, b.y, tolerance);
}

/// @brief The share of 100 x 100 area samples @p in accepts.
template <class F>
float share(const shape2d& s, F in) {
  int n = 0;
  for (int i = 0; i < 100; ++i)
    for (int j = 0; j < 100; ++j) {
      const vec2 p = s.sample_area((i + 0.5f) / 100, (j + 0.5f) / 100);
      EXPECT_TRUE(s.contains(p)) << p.x << "," << p.y;
      n += in(p) ? 1 : 0;
    }
  return static_cast<float>(n) / 10000.0f;
}

} // namespace

// ── Areas ─────────────────────────────────────────────────────────────────────

TEST(Shape2dTest, BoxAndCircleContainTheirEdge) {
  const shape2d b = box(20, 10, {5, 0});
  EXPECT_TRUE(b.has_area());
  EXPECT_TRUE(b.contains({15, 5}));
  EXPECT_FALSE(b.contains({15.1f, 0}));
  EXPECT_FLOAT_EQ(b.depth({5, 0}), 5.0f);
  EXPECT_FLOAT_EQ(b.depth({13, 0}), 2.0f);
  EXPECT_FLOAT_EQ(b.depth({50, 0}), 0.0f);
  const shape2d c = circle(10, {1, 1});
  EXPECT_TRUE(c.contains({11, 1}));
  EXPECT_FALSE(c.contains({9, 9}));
  EXPECT_FLOAT_EQ(c.depth({1, 5}), 6.0f);
  EXPECT_FLOAT_EQ(c.bounds().max.x, 11.0f);
}

TEST(Shape2dTest, PolygonIsConcave) {
  const shape2d p = with_points(shape_kind::polygon, kL);
  EXPECT_TRUE(p.contains({5, 25}));
  EXPECT_TRUE(p.contains({40, 5}));
  EXPECT_FALSE(p.contains({30, 20}));
  EXPECT_FLOAT_EQ(p.depth({5, 25}), 5.0f);
  EXPECT_FLOAT_EQ(p.length(), 140.0f);
}

TEST(Shape2dTest, OpenShapesHaveNoArea) {
  const shape2d l = with_points(shape_kind::line, {{0, 0}, {10, 0}});
  EXPECT_FALSE(l.has_area());
  EXPECT_FALSE(l.contains({5, 0}));
  EXPECT_TRUE(l.convex_pieces().empty());
  EXPECT_FALSE(with_points(shape_kind::spline, {{0, 0}, {10, 0}, {10, 10}}).has_area());
  EXPECT_TRUE(with_points(shape_kind::spline, {{0, 0}, {10, 0}, {10, 10}}, true).has_area());
}

TEST(Shape2dTest, DegenerateShapesAreHarmless) {
  EXPECT_FALSE(box(-5, 10).has_area());
  EXPECT_FLOAT_EQ(box(-5, 10).length(), 20.0f);
  EXPECT_FALSE(circle(-1).contains({0, 0}));
  for (shape_kind k : {shape_kind::none, shape_kind::point, shape_kind::box, shape_kind::circle, shape_kind::line,
           shape_kind::polygon, shape_kind::spline}) {
    const shape2d empty({.kind = k});
    EXPECT_FALSE(empty.has_area());
    EXPECT_FLOAT_EQ(empty.length(), 0.0f);
    expect_near(empty.point_at(3).point, {});
    expect_near(empty.closest({4, 4}).point, {});
    expect_near(empty.sample_area(0.5f, 0.5f), {});
    for (const auto& points : {std::vector<vec2>{{3, 3}}, std::vector<vec2>{{3, 3}, {3, 3}}}) {
      const shape2d same({.kind = k, .points = points, .closed = true});
      EXPECT_FALSE(same.contains({3, 3}));
      EXPECT_FLOAT_EQ(same.length(), 0.0f);
    }
  }
}

TEST(Shape2dTest, SamplesAreEvenByArea) {
  EXPECT_NEAR(share(circle(10), [](vec2 p) { return p.length() < 7.0711f; }), 0.5f, 0.02f);
  EXPECT_NEAR(share(box(100, 2), [](vec2 p) { return p.x < -25; }), 0.25f, 0.02f);
  EXPECT_NEAR(share(with_points(shape_kind::polygon, kL), [](vec2 p) { return p.y > 10; }), 1.0f / 3.0f, 0.02f);
}

TEST(Shape2dTest, ConvexPiecesAddUp) {
  const shape2d l = with_points(shape_kind::polygon, kL);
  float area = 0.0f;
  for (const auto& piece : l.convex_pieces())
    for (size_t i = 0; i < piece.size(); ++i) {
      const vec2 a = piece[i], b = piece[(i + 1) % piece.size()];
      area += 0.5f * (a.x * b.y - b.x * a.y);
    }
  EXPECT_NEAR(std::abs(area), 600.0f, 0.1f);
}

TEST(Shape2dTest, ACrossingPolygonHasNoPieces) {
  const shape2d p = with_points(shape_kind::polygon, {{0, 0}, {20, 10}, {20, 0}, {0, 20}});
  EXPECT_TRUE(p.crosses_itself());
  EXPECT_TRUE(p.convex_pieces().empty());
  EXPECT_NEAR(p.closest(p.sample_area(0.3f, 0.7f)).distance, 0.3f * p.length(), 1e-2f);
  EXPECT_FALSE(with_points(shape_kind::polygon, kL).crosses_itself());
}

// ── Outlines ──────────────────────────────────────────────────────────────────

TEST(Shape2dTest, PointAtClampsOpenAndWrapsClosed) {
  const shape2d l = with_points(shape_kind::line, {{0, 0}, {10, 0}, {10, 20}});
  EXPECT_FLOAT_EQ(l.length(), 30.0f);
  expect_near(l.point_at(15).point, {10, 5});
  expect_near(l.point_at(15).direction, {0, 1});
  expect_near(l.point_at(-4).point, {0, 0});
  expect_near(l.point_at(99).point, {10, 20});
  const shape2d b = box(10, 10);
  expect_near(b.point_at(0).point, {-5, -5});
  expect_near(b.point_at(45).point, {0, -5});
  expect_near(b.point_at(-5).point, {-5, 0});
  expect_near(circle(10).point_at(5 * 3.14159265f).point, {0, 10});
}

TEST(Shape2dTest, NormalsPointOutwardForBothWindings) {
  std::vector<vec2> back(kL.rbegin(), kL.rend());
  for (const auto& points : {kL, back}) {
    const shape2d p = with_points(shape_kind::polygon, points);
    expect_near(p.closest({20, -5}).normal, {0, -1});
    expect_near(p.closest({20, 1}).normal, {0, -1});
    expect_near(p.closest({50, 5}).normal, {1, 0});
  }
  expect_near(box(10, 10).closest({4, 0}).normal, {1, 0});
  expect_near(circle(10).closest({0, 3}).normal, {0, 1});
  expect_near(circle(10).closest({0, 0}).normal, {0, 0});
  // An open outline: the right-hand side, down for left to right.
  expect_near(with_points(shape_kind::line, {{0, 0}, {10, 0}}).point_at(5).normal, {0, 1});
}

TEST(Shape2dTest, ClosestGivesItsDistanceAlong) {
  for (const shape2d& s : {box(30, 10), circle(12), with_points(shape_kind::polygon, kL),
           with_points(shape_kind::spline, {{0, 0}, {30, 5}, {20, 40}, {-10, 20}}, true)}) {
    for (float d = 0.5f; d < s.length(); d += s.length() / 17.0f) {
      const outline_point at = s.point_at(d);
      EXPECT_NEAR(s.closest(at.point).distance, d, 0.02f);
      EXPECT_NEAR((s.closest(at.point + at.normal).point - at.point).length(), 0.0f, 0.02f);
    }
  }
}

TEST(Shape2dTest, SplinePassesThroughItsPointsAtEvenSpeed) {
  const std::vector<vec2> points{{0, 0}, {40, 0}, {40, 0}, {45, 30}, {200, 35}, {210, 0}};
  for (bool closed : {false, true}) {
    const shape2d s = with_points(shape_kind::spline, points, closed);
    for (vec2 p : points)
      EXPECT_LT((s.closest(p).point - p).length(), 1e-3f);
    vec2 before = s.point_at(0).point;
    for (float d = 2.0f; d < s.length(); d += 2.0f) {
      const vec2 now = s.point_at(d).point;
      EXPECT_NEAR((now - before).length(), 2.0f, 0.2f);
      before = now;
    }
  }
  // Two points: a straight line.
  EXPECT_FLOAT_EQ(with_points(shape_kind::spline, {{0, 0}, {10, 0}}).length(), 10.0f);
}

TEST(Shape2dTest, EdgeSamplesAreEvenByLength) {
  int on_long_sides = 0;
  for (int i = 0; i < 1000; ++i)
    on_long_sides += std::abs(box(90, 10).sample_edge((i + 0.5f) / 1000).normal.y) > 0.5f ? 1 : 0;
  EXPECT_EQ(on_long_sides, 900);
}

// ── Change of kind ────────────────────────────────────────────────────────────

TEST(Shape2dTest, ConversionKeepsPlaceAndSize) {
  const shape_params from{.kind = shape_kind::box, .offset = {10, 20}, .width = 40, .height = 30};
  const shape_kind kinds[] = {
      shape_kind::box, shape_kind::circle, shape_kind::line, shape_kind::polygon, shape_kind::spline};
  for (shape_kind a : kinds) {
    for (shape_kind b : kinds) {
      const shape2d first(converted_shape(from, a));
      const shape2d second(converted_shape(first.params(), b));
      const rect r = second.bounds();
      expect_near((r.min + r.max) * 0.5f, {10, 20}, 20.0f);
      EXPECT_NEAR(std::max(r.max.x - r.min.x, r.max.y - r.min.y), 45, 20) << int(a) << int(b);
    }
  }
  EXPECT_TRUE(shape2d(converted_shape(from, shape_kind::spline)).has_area());
  const shape_params line{.kind = shape_kind::line, .points = {{0, 0}, {10, 0}}};
  EXPECT_TRUE(shape2d(converted_shape(line, shape_kind::polygon)).has_area());
}
