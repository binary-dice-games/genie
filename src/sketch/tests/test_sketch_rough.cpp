// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/sketch/sketch_geometry.hpp"
#include "src/sketch/sketch_primitives.hpp"
#include "src/sketch/sketch_rough.hpp"

#include <cmath>

using namespace bdg::genie;

namespace {

float dist_to_line(vec2 p, vec2 a, vec2 b) {
  vec2 d = b - a;
  return std::fabs((p.x - a.x) * d.y - (p.y - a.y) * d.x) / d.length();
}

float polygon_area(const std::vector<vec2>& p) {
  float s = 0;
  for (std::size_t i = 0; i < p.size(); ++i) {
    vec2 a = p[i], b = p[(i + 1) % p.size()];
    s += a.x * b.y - b.x * a.y;
  }
  return std::fabs(s) * 0.5f;
}

float triangles_area(const std::vector<vec2>& t) {
  float s = 0;
  for (std::size_t i = 0; i + 2 < t.size(); i += 3)
    s += std::fabs((t[i + 1].x - t[i].x) * (t[i + 2].y - t[i].y) - (t[i + 2].x - t[i].x) * (t[i + 1].y - t[i].y)) * 0.5f;
  return s;
}

} // namespace

TEST(SketchRoughTest, ArchitectIsExact) {
  auto l = rough_line({0, 0}, {100, 40}, 0, 5);
  ASSERT_EQ(l.size(), 2u);
  EXPECT_FLOAT_EQ(l[1].x, 100);
  EXPECT_EQ(rough_double_line({0, 0}, {10, 0}, 0, 5).size(), 1u);
}

TEST(SketchRoughTest, SameSeedSameOutputDifferentSeedDiffers) {
  auto a = rough_line({0, 0}, {200, 0}, 1, 11);
  auto b = rough_line({0, 0}, {200, 0}, 1, 11);
  auto c = rough_line({0, 0}, {200, 0}, 1, 12);
  ASSERT_EQ(a.size(), b.size());
  bool same = true;
  bool differs = false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    same = same && a[i].x == b[i].x && a[i].y == b[i].y;
    differs = differs || a[i].y != c[i].y;
  }
  EXPECT_TRUE(same);
  EXPECT_TRUE(differs);
}

TEST(SketchRoughTest, JitterIsBoundedByLengthFraction) {
  // Perpendicular deviation can never exceed amp * 3 (the cap) plus ends nudge.
  for (int rough = 1; rough <= 2; ++rough) {
    auto l = rough_line({0, 0}, {500, 0}, rough, 3);
    float amp = rough_amplitude(rough);
    for (auto& p : l)
      EXPECT_LE(std::fabs(p.y), amp * 3.0f + 0.01f);
  }
  // Short segments must not scribble: a 5-unit line stays within ~0.4 * amp.
  for (auto& p : rough_line({0, 0}, {5, 0}, 2, 3))
    EXPECT_LE(std::fabs(p.y), 1.9f * 0.4f + 0.01f);
}

TEST(SketchRoughTest, RoughDoubleLineHasTwoPasses) {
  EXPECT_EQ(rough_double_line({0, 0}, {50, 0}, 1, 1).size(), 2u);
  EXPECT_EQ(rough_polyline({{0, 0}, {10, 0}, {10, 10}}, false, 1, 1).size(), 4u);
  EXPECT_EQ(rough_polyline({{0, 0}, {10, 0}, {10, 10}}, true, 1, 1).size(), 6u);
  EXPECT_TRUE(rough_polyline({{0, 0}}, false, 1, 1).empty());
}

TEST(SketchRoughTest, HachureLinesLieInsideTheSquare) {
  std::vector<std::vector<vec2>> rings{{{0, 0}, {100, 0}, {100, 100}, {0, 100}}};
  auto lines = hachure_lines(rings, -0.7f, 10.0f);
  ASSERT_GT(lines.size(), 8u);
  for (auto& [a, b] : lines) {
    EXPECT_GE(a.x, -0.01f);
    EXPECT_LE(a.x, 100.01f);
    EXPECT_GE(b.y, -0.01f);
    EXPECT_LE(b.y, 100.01f);
  }
}

TEST(SketchRoughTest, HachureSkipsHoles) {
  std::vector<std::vector<vec2>> rings{{{0, 0}, {100, 0}, {100, 100}, {0, 100}}, {{30, 30}, {70, 30}, {70, 70}, {30, 70}}};
  auto lines = hachure_lines(rings, 0.0f, 5.0f);
  for (auto& [a, b] : lines) {
    vec2 mid = (a + b) * 0.5f;
    EXPECT_FALSE(mid.x > 31 && mid.x < 69 && mid.y > 31 && mid.y < 69);
  }
}

TEST(SketchRoughTest, ChaikinKeepsOpenEndpointsAndGrows) {
  std::vector<vec2> pts{{0, 0}, {10, 0}, {10, 10}};
  auto o = chaikin(pts, false, 2);
  EXPECT_FLOAT_EQ(o.front().x, 0);
  EXPECT_FLOAT_EQ(o.back().y, 10);
  EXPECT_GT(o.size(), pts.size());
  EXPECT_EQ(chaikin(pts, true, 0).size(), 3u);
}

TEST(SketchRoughTest, TriangulationCoversConcavePolygonArea) {
  std::vector<vec2> u{{0, 0}, {30, 0}, {30, 30}, {20, 30}, {20, 10}, {10, 10}, {10, 30}, {0, 30}};
  auto tris = triangulate(u);
  ASSERT_EQ(tris.size() % 3, 0u);
  EXPECT_EQ(tris.size(), (u.size() - 2) * 3);
  EXPECT_NEAR(triangles_area(tris), polygon_area(u), 0.01f);
  // Winding must not matter.
  std::vector<vec2> rev(u.rbegin(), u.rend());
  EXPECT_NEAR(triangles_area(triangulate(rev)), polygon_area(u), 0.01f);
  EXPECT_TRUE(triangulate({{0, 0}, {1, 1}}).empty());
}

// -- primitives ---------------------------------------------------------------

namespace {

std::vector<sketch_prim> build(const sketch_shape& s, sketch_style st) {
  std::vector<sketch_prim> out;
  build_sketch_primitives(s, st, out);
  return out;
}

sketch_shape make_rect(float w, float h) {
  sketch_shape s;
  s.kind = sketch_kind::Rectangle;
  s.size = {w, h};
  return s;
}

} // namespace

TEST(SketchPrimitivesTest, ArchitectRectangleIsOneExactClosedStroke) {
  sketch_style st;
  st.roughness = 0;
  auto prims = build(make_rect(40, 20), st);
  ASSERT_EQ(prims.size(), 1u);
  EXPECT_TRUE(prims[0].closed);
  EXPECT_EQ(prims[0].points.size(), 4u);
  EXPECT_FLOAT_EQ(prims[0].points[2].x, 40);
}

TEST(SketchPrimitivesTest, RoughRectangleIsDeterministicAndDoubleStroked) {
  sketch_style st;
  st.seed = 42;
  auto a = build(make_rect(80, 40), st);
  auto b = build(make_rect(80, 40), st);
  ASSERT_EQ(a.size(), 8u); // 4 edges x 2 passes
  ASSERT_EQ(a.size(), b.size());
  for (std::size_t i = 0; i < a.size(); ++i)
    ASSERT_EQ(a[i].points.size(), b[i].points.size());
  EXPECT_FLOAT_EQ(a[3].points[1].y, b[3].points[1].y);
  st.seed = 43;
  auto c = build(make_rect(80, 40), st);
  EXPECT_NE(a[0].points[1].y, c[0].points[1].y);
}

TEST(SketchPrimitivesTest, OpacityScalesAlpha) {
  sketch_style st;
  st.roughness = 0;
  st.opacity = 0.5f;
  EXPECT_FLOAT_EQ(build(make_rect(10, 10), st)[0].color.a, 0.5f);
}

TEST(SketchPrimitivesTest, SolidFillCoversTheRectangle) {
  sketch_style st;
  st.roughness = 0;
  st.fill_style = 1;
  st.fill_color = {0, 0, 1, 1};
  auto prims = build(make_rect(40, 20), st);
  ASSERT_GE(prims.size(), 2u);
  EXPECT_EQ(prims[0].type, sketch_prim::kind::Fill);
  EXPECT_NEAR(triangles_area(prims[0].points), 800.0f, 0.01f);
}

TEST(SketchPrimitivesTest, NoFillWhenTransparentOrStyleNone) {
  sketch_style st;
  st.roughness = 0;
  st.fill_style = 1;
  st.fill_color = {0, 0, 1, 0};
  EXPECT_EQ(build(make_rect(10, 10), st).size(), 1u);
  st.fill_color = {0, 0, 1, 1};
  st.fill_style = 0;
  EXPECT_EQ(build(make_rect(10, 10), st).size(), 1u);
}

TEST(SketchPrimitivesTest, CellShapeSolidFillMatchesCellAreaAndSkipsHoles) {
  sketch_shape s;
  s.kind = sketch_kind::CellShape;
  s.cell_size = 10.0f;
  for (int y = 0; y < 5; ++y)
    for (int x = 0; x < 5; ++x)
      if (!(x >= 1 && x <= 3 && y >= 1 && y <= 3))
        s.cells.set(x, y, true);
  sketch_style st;
  st.roughness = 0;
  st.fill_style = 1;
  st.fill_color = {0, 1, 0, 1};
  auto prims = build(s, st);
  float fill = 0;
  int strokes = 0;
  for (auto& p : prims) {
    if (p.type == sketch_prim::kind::Fill)
      fill += triangles_area(p.points);
    else
      ++strokes;
  }
  EXPECT_NEAR(fill, 1600.0f, 0.01f);
  EXPECT_EQ(strokes, 2); // outer ring and hole
}

TEST(SketchPrimitivesTest, RoundedCornersAddVertices) {
  sketch_shape s;
  s.kind = sketch_kind::CellShape;
  s.cell_size = 10.0f;
  s.cells.set(0, 0, true);
  s.cells.set(1, 0, true);
  sketch_style st;
  st.roughness = 0;
  auto sharp = build(s, st);
  st.rounded_corners = true;
  auto round = build(s, st);
  EXPECT_GT(round[0].points.size(), sharp[0].points.size());
}

TEST(SketchPrimitivesTest, ArrowAddsAHead) {
  sketch_shape s;
  s.kind = sketch_kind::Arrow;
  s.points = {{0, 0}, {100, 0}};
  sketch_style st;
  st.roughness = 0;
  auto prims = build(s, st);
  ASSERT_EQ(prims.size(), 2u);
  EXPECT_EQ(prims[1].points.size(), 3u);
  EXPECT_FLOAT_EQ(prims[1].points[1].x, 100.0f);
}

TEST(SketchPrimitivesTest, TextAndMissingSymbol) {
  sketch_shape t;
  t.kind = sketch_kind::Text;
  t.origin = {5, 6};
  sketch_style st;
  st.text = "Boss arena";
  auto tp = build(t, st);
  ASSERT_EQ(tp.size(), 1u);
  EXPECT_EQ(tp[0].type, sketch_prim::kind::Text);
  EXPECT_EQ(tp[0].text, "Boss arena");

  sketch_shape sym = make_rect(32, 32);
  sym.kind = sketch_kind::Symbol;
  auto sp = build(sym, st);
  ASSERT_EQ(sp.size(), 2u);
  EXPECT_EQ(sp[0].dash, 1);
  EXPECT_EQ(sp[1].text, "?");
}

TEST(SketchPrimitivesTest, HachureFillProducesStrokesInsideThePolygon) {
  sketch_style st;
  st.roughness = 0;
  st.fill_style = 2;
  st.fill_color = {1, 0, 0, 1};
  auto prims = build(make_rect(100, 100), st);
  ASSERT_GT(prims.size(), 5u);
  for (std::size_t i = 0; i + 1 < prims.size(); ++i)
    for (auto& p : prims[i].points) {
      EXPECT_GE(p.x, -0.01f);
      EXPECT_LE(p.x, 100.01f);
    }
}
