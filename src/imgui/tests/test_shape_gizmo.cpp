// MIT License © 2026 Binary Dice Games
/// @file test_shape_gizmo.cpp
/// @brief Handles and drags of the shape gizmo, without a viewport
///        (spec/74_shapes/DESIGN.md section 5.1).
#include <gtest/gtest.h>

#include "src/imgui/shape_gizmo.hpp"
#include "src/math/view_2d.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace genie = bdg::genie;
using genie::shape2d;
using genie::shape_handle;
using genie::shape_kind;
using genie::shape_params;
using genie::shape_part;
using genie::vec2;

namespace {

void expect_at(vec2 got, vec2 want, float tolerance = 1e-3f) {
  EXPECT_NEAR(got.x, want.x, tolerance);
  EXPECT_NEAR(got.y, want.y, tolerance);
}

const shape_params kBox{.kind = shape_kind::box, .offset = {10.0f, 20.0f}, .width = 40.0f, .height = 20.0f};

shape_handle edge(const shape_params& p, int x, int y) {
  for (const shape_handle& h : genie::shape_handles(shape2d(p)))
    if (h.part == shape_part::edge && h.side_x == x && h.side_y == y)
      return h;
  ADD_FAILURE() << "no handle";
  return {};
}

int count(const std::vector<shape_handle>& handles, shape_part part) {
  return static_cast<int>(
      std::count_if(handles.begin(), handles.end(), [&](const shape_handle& h) { return h.part == part; }));
}

shape_params with_points(shape_kind kind, std::vector<vec2> points, bool closed = false) {
  return {.kind = kind, .points = std::move(points), .closed = closed};
}

} // namespace

TEST(ShapeGizmo, TheOppositeSideOfABoxStays) {
  for (int x = -1; x <= 1; ++x) {
    for (int y = -1; y <= 1; ++y) {
      if (x == 0 && y == 0)
        continue;
      const shape_handle h = edge(kBox, x, y);
      const shape_params now = genie::drag_shape(kBox, h, h.on + vec2{6.0f, 4.0f});
      const genie::rect was = shape2d(kBox).bounds(), is = shape2d(now).bounds();
      EXPECT_NEAR(is.min.x, was.min.x + (x < 0 ? 6.0f : 0.0f), 1e-3f);
      EXPECT_NEAR(is.max.x, was.max.x + (x > 0 ? 6.0f : 0.0f), 1e-3f);
      EXPECT_NEAR(is.min.y, was.min.y + (y < 0 ? 4.0f : 0.0f), 1e-3f);
      EXPECT_NEAR(is.max.y, was.max.y + (y > 0 ? 4.0f : 0.0f), 1e-3f);
    }
  }
}

TEST(ShapeGizmo, ABoxKeepsItsCentreOnRequestAndNeverTurnsInsideOut) {
  const shape_handle right = edge(kBox, 1, 0);
  const shape_params about = genie::drag_shape(kBox, right, {40.0f, 20.0f}, true);
  expect_at(about.offset, kBox.offset);
  EXPECT_NEAR(about.width, 60.0f, 1e-3f);
  const shape_params flat = genie::drag_shape(kBox, right, {-500.0f, 20.0f});
  EXPECT_EQ(flat.width, 0.0f);
  expect_at(flat.offset, {-10.0f, 20.0f}); // at the left side, which stayed
}

TEST(ShapeGizmo, CircleAndCentre) {
  const shape_params circle{.kind = shape_kind::circle, .offset = {5.0f, 0.0f}, .radius = 10.0f};
  const auto handles = genie::shape_handles(shape2d(circle));
  ASSERT_EQ(handles.size(), 2u);
  expect_at(handles[0].at, {15.0f, 0.0f});
  EXPECT_NEAR(genie::drag_shape(circle, handles[0], {5.0f, 30.0f}).radius, 30.0f, 1e-3f);
  expect_at(genie::drag_shape(circle, handles[1], {1.0f, 2.0f}).offset, {1.0f, 2.0f});

  const shape_params point{.kind = shape_kind::point, .offset = {3.0f, 4.0f}};
  const auto one = genie::shape_handles(shape2d(point));
  ASSERT_EQ(one.size(), 1u);
  expect_at(one[0].at, {3.0f, 4.0f});
}

TEST(ShapeGizmo, TheHandlesOfATinyShapeCanStillBeGrabbed) {
  const shape_params tiny{.kind = shape_kind::box, .width = 1.0f, .height = 1.0f};
  for (const shape_handle& h : genie::shape_handles(shape2d(tiny), {26.0f, 13.0f})) {
    if (h.part != shape_part::edge)
      continue;
    EXPECT_NEAR(std::abs(h.at.x), h.side_x != 0 ? 26.0f : 0.0f, 1e-3f);
    EXPECT_NEAR(std::abs(h.at.y), h.side_y != 0 ? 13.0f : 0.0f, 1e-3f);
    EXPECT_NEAR(std::abs(h.on.x), h.side_x != 0 ? 0.5f : 0.0f, 1e-3f);
  }
}

TEST(ShapeGizmo, PointsAreMovedAddedAndRemoved) {
  const shape_params line = with_points(shape_kind::line, {{0.0f, 0.0f}, {10.0f, 0.0f}, {10.0f, 10.0f}});
  const auto handles = genie::shape_handles(shape2d(line));
  EXPECT_EQ(count(handles, shape_part::point), 3);
  EXPECT_EQ(count(handles, shape_part::section), 2);
  // The object stands on the first point of a way.
  EXPECT_EQ(count(genie::shape_handles(shape2d(line), {}, true), shape_part::point), 2);
  const shape_params polygon = with_points(shape_kind::polygon, line.points);
  EXPECT_EQ(count(genie::shape_handles(shape2d(polygon)), shape_part::section), 3);
  EXPECT_EQ(count(genie::shape_handles(shape2d(polygon), {}, true), shape_part::point), 3);

  expect_at(genie::drag_shape(line, handles[1], {7.0f, 8.0f}).points[1], {7.0f, 8.0f});
  const shape_handle section = handles[3];
  ASSERT_EQ(section.part, shape_part::section);
  expect_at(section.at, {5.0f, 0.0f});
  const shape_params more = genie::drag_shape(line, section, {5.0f, -3.0f});
  ASSERT_EQ(more.points.size(), 4u);
  expect_at(more.points[1], {5.0f, -3.0f});
  expect_at(more.points[2], {10.0f, 0.0f});
  // The last section of a closed outline adds after the last point.
  const auto closed = genie::shape_handles(shape2d(polygon));
  expect_at(genie::drag_shape(polygon, closed.back(), {2.0f, 7.0f}).points[3], {2.0f, 7.0f});

  const auto fewer = genie::without_point(line, 1);
  ASSERT_TRUE(fewer);
  ASSERT_EQ(fewer->points.size(), 2u);
  expect_at(fewer->points[1], {10.0f, 10.0f});
  EXPECT_FALSE(genie::without_point(*fewer, 0));
  EXPECT_FALSE(genie::without_point(polygon, 0));
  EXPECT_FALSE(genie::without_point(with_points(shape_kind::spline, line.points, true), 0));
  EXPECT_TRUE(genie::without_point(with_points(shape_kind::spline, line.points), 0));
  EXPECT_FALSE(genie::without_point(kBox, 0));
}

TEST(ShapeGizmo, TheSectionHandlesOfASplineLieOnTheCurve) {
  const shape_params p =
      with_points(shape_kind::spline, {{0.0f, 0.0f}, {50.0f, 40.0f}, {100.0f, 0.0f}, {50.0f, -60.0f}}, true);
  const shape2d shape(p);
  const auto handles = genie::shape_handles(shape);
  EXPECT_EQ(count(handles, shape_part::section), 4);
  for (const shape_handle& h : handles)
    EXPECT_LT((shape.closest(h.at).point - h.at).length(), 0.3f);
}

TEST(ShapeGizmo, AHandleFollowsThePointerInEveryView) {
  for (const genie::view_pitch pitch :
       {genie::view_pitch::top, genie::view_pitch::side, genie::view_pitch::isometric}) {
    for (const float perspective : {0.0f, 0.3f}) {
      genie::view_2d view{{32.0f, 48.0f}, 2.0f, {400.0f, 400.0f}, {10.0f, 5.0f}};
      view.pitch = pitch;
      view.heading = genie::heading_for(genie::view_heading::north, pitch);
      view.perspective = perspective;
      // Standing in the plane of a vertical scene, turned, mirrored and scaled.
      const auto standing = [&](vec2 p) {
        const vec2 q{-p.x * 2.0f + 20.0f, p.y * 0.5f + p.x * 0.3f - 30.0f};
        return view.to_screen_upright({q.x, 60.0f}, {q.x, 60.0f + q.y});
      };
      const vec2 want = standing({25.0f, -40.0f});
      const vec2 got = genie::point_drawn_at(standing, {0.0f, 0.0f}, want);
      const vec2 drawn = standing(got);
      EXPECT_NEAR(drawn.x, want.x, 0.05f);
      EXPECT_NEAR(drawn.y, want.y, 0.05f);
      expect_at(got, {25.0f, -40.0f}, 0.1f);
    }
  }
}

TEST(ShapeGizmo, EdgeOnAPointMovesOnlyAlongWhatShows) {
  const auto edge_on = [](vec2 p) { return vec2{p.x * 2.0f, 5.0f}; };
  expect_at(genie::point_drawn_at(edge_on, {1.0f, 7.0f}, {12.0f, 90.0f}), {6.0f, 7.0f});
}
