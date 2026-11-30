// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/sketch/svg_shapes.hpp"

#include <cmath>
#include <string>

using namespace bdg::genie;

namespace {

const char* kSquare =
    R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50"><rect x="10" y="5" width="30" height="20" fill="#ff0000" stroke="#0000ff" stroke-width="2"/></svg>)svg";

svg_document parse(const std::string& s) {
  svg_document d;
  std::string err;
  EXPECT_TRUE(parse_svg(s, d, &err)) << err;
  return d;
}

void bounds(const std::vector<sketch_prim>& prims, vec2& lo, vec2& hi) {
  lo = {1e9f, 1e9f};
  hi = {-1e9f, -1e9f};
  for (auto& p : prims)
    for (auto& v : p.points) {
      lo = {std::min(lo.x, v.x), std::min(lo.y, v.y)};
      hi = {std::max(hi.x, v.x), std::max(hi.y, v.y)};
    }
}

} // namespace

TEST(SvgShapesTest, ParsesBoxFillAndStroke) {
  auto d = parse(kSquare);
  EXPECT_FLOAT_EQ(d.width, 100.0f);
  EXPECT_FLOAT_EQ(d.height, 50.0f);
  ASSERT_EQ(d.shapes.size(), 1u);
  const auto& s = d.shapes[0];
  EXPECT_TRUE(s.has_fill);
  EXPECT_NEAR(s.fill.r, 1.0f, 1e-3f);
  EXPECT_NEAR(s.stroke.b, 1.0f, 1e-3f);
  EXPECT_FLOAT_EQ(s.stroke_width, 2.0f);
  ASSERT_EQ(s.paths.size(), 1u);
  EXPECT_TRUE(s.paths[0].closed);
  EXPECT_EQ(s.paths[0].points.size(), 4u);
}

TEST(SvgShapesTest, CirclesAndCurvesFlattenToManyPoints) {
  auto d = parse(R"svg(<svg viewBox="0 0 20 20"><circle cx="10" cy="10" r="8" fill="none" stroke="#000"/></svg>)svg");
  ASSERT_EQ(d.shapes.size(), 1u);
  EXPECT_GT(d.shapes[0].paths[0].points.size(), 12u);
  for (auto& p : d.shapes[0].paths[0].points)
    EXPECT_NEAR(std::hypot(p.x - 10, p.y - 10), 8.0f, 0.3f);
}

TEST(SvgShapesTest, TransformsAndGroupsApply) {
  auto d = parse(R"svg(<svg viewBox="0 0 100 100"><g transform="translate(50 0)"><rect width="10" height="10" fill="#000"/></g></svg>)svg");
  ASSERT_EQ(d.shapes.size(), 1u);
  float minx = 1e9f;
  for (auto& p : d.shapes[0].paths[0].points)
    minx = std::min(minx, p.x);
  EXPECT_NEAR(minx, 50.0f, 1e-3f);
}

TEST(SvgShapesTest, InvalidAndOversizeAreRejected) {
  svg_document d;
  std::string err;
  EXPECT_FALSE(parse_svg(std::string(300 * 1024, ' '), d, &err));
  EXPECT_NE(err.find("256"), std::string::npos);
  EXPECT_FALSE(parse_svg("this is not an svg", d, &err));
  EXPECT_FALSE(parse_svg(R"svg(<svg viewBox="0 0 0 0"></svg>)svg", d, &err)); // no size
}

TEST(SvgShapesTest, TooManySegmentsRejected) {
  std::string path = "<svg viewBox=\"0 0 100 100\"><path fill=\"none\" stroke=\"#000\" d=\"M0 0";
  for (int i = 0; i < 2100; ++i)
    path += " L" + std::to_string(i % 100) + " " + std::to_string((i * 7) % 100);
  path += "\"/></svg>";
  svg_document d;
  std::string err;
  EXPECT_FALSE(parse_svg(path, d, &err));
  EXPECT_NE(err.find("2000"), std::string::npos);
}

TEST(SvgShapesTest, UnsupportedFeaturesWarnAndAreSkipped) {
  auto d = parse(R"svg(<svg viewBox="0 0 10 10"><filter id="f"/><text x="1" y="1">hi</text><rect width="5" height="5" fill="#000"/></svg>)svg");
  EXPECT_GE(d.warnings.size(), 2u);
  EXPECT_EQ(d.shapes.size(), 1u);
}

TEST(SvgShapesTest, PlacementScalesIntoTheBox) {
  auto d = parse(kSquare);
  svg_placement pl;
  pl.origin = {1000, 2000};
  pl.size = {200, 100}; // 2x
  pl.roughness = 0;
  std::vector<sketch_prim> prims;
  build_svg_primitives(d, pl, prims);
  ASSERT_FALSE(prims.empty());
  vec2 lo, hi;
  bounds(prims, lo, hi);
  EXPECT_NEAR(lo.x, 1020.0f, 0.01f);
  EXPECT_NEAR(lo.y, 2010.0f, 0.01f);
  EXPECT_NEAR(hi.x, 1080.0f, 0.01f);
  EXPECT_NEAR(hi.y, 2050.0f, 0.01f);
}

TEST(SvgShapesTest, TintReplacesColorsButKeepsAlpha) {
  auto d = parse(kSquare);
  svg_placement pl;
  pl.roughness = 0;
  pl.size = {100, 50};
  pl.tint = {0, 1, 0, 1};
  std::vector<sketch_prim> prims;
  build_svg_primitives(d, pl, prims);
  ASSERT_FALSE(prims.empty());
  for (auto& p : prims) {
    EXPECT_FLOAT_EQ(p.color.g, 1.0f);
    EXPECT_FLOAT_EQ(p.color.r, 0.0f);
  }
}

TEST(SvgShapesTest, RoughSymbolIsDeterministic) {
  auto d = parse(kSquare);
  svg_placement pl;
  pl.size = {100, 50};
  pl.seed = 9;
  std::vector<sketch_prim> a, b;
  build_svg_primitives(d, pl, a);
  build_svg_primitives(d, pl, b);
  ASSERT_EQ(a.size(), b.size());
  for (std::size_t i = 0; i < a.size(); ++i)
    ASSERT_EQ(a[i].points.size(), b[i].points.size());
  pl.seed = 10;
  std::vector<sketch_prim> c;
  build_svg_primitives(d, pl, c);
  bool differs = false;
  for (std::size_t i = 0; i < a.size() && i < c.size(); ++i)
    if (!a[i].points.empty() && !c[i].points.empty() && a[i].points[0].y != c[i].points[0].y)
      differs = true;
  EXPECT_TRUE(differs);
}
