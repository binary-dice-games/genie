// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/sketch/sketch_raster.hpp"

#include <cstdlib>
#include <filesystem>

using namespace bdg::genie;

namespace {

const std::uint8_t* px(const raster_image& img, int x, int y) {
  return &img.rgba[(static_cast<std::size_t>(y) * img.width + x) * 4];
}

sketch_prim stroke(std::vector<vec2> pts, color4 c, float w = 4.0f) {
  sketch_prim p;
  p.type = sketch_prim::kind::Stroke;
  p.points = std::move(pts);
  p.color = c;
  p.width = w;
  return p;
}

} // namespace

TEST(SketchRasterTest, SizeFollowsAspectAndBackgroundFills) {
  auto img = rasterize_sketch({}, rect{{0, 0}, {200, 100}}, 100, {1, 1, 1, 1});
  EXPECT_EQ(img.width, 100);
  EXPECT_EQ(img.height, 50);
  EXPECT_EQ(px(img, 10, 10)[0], 255);
  EXPECT_EQ(px(img, 10, 10)[3], 255);
  auto clear = rasterize_sketch({}, rect{{0, 0}, {10, 10}}, 8, {0, 0, 0, 0});
  EXPECT_EQ(px(clear, 3, 3)[3], 0);
}

TEST(SketchRasterTest, WorldPointLandsWhereTheScaleSays) {
  // 2 px per world unit; a thick horizontal line at world y = 25.
  auto img = rasterize_sketch({stroke({{0, 25}, {100, 25}}, {1, 0, 0, 1}, 4.0f)}, rect{{0, 0}, {100, 50}}, 200, {1, 1, 1, 1});
  ASSERT_EQ(img.height, 100);
  const auto* on = px(img, 100, 50); // world (50, 25)
  EXPECT_EQ(on[0], 255);
  EXPECT_LT(on[1], 10);
  const auto* off = px(img, 100, 10);
  EXPECT_EQ(off[1], 255);
}

TEST(SketchRasterTest, FillCoversTriangleOnly) {
  sketch_prim f;
  f.type = sketch_prim::kind::Fill;
  f.points = {{10, 10}, {90, 10}, {10, 90}};
  f.color = {0, 0, 1, 1};
  auto img = rasterize_sketch({f}, rect{{0, 0}, {100, 100}}, 100, {1, 1, 1, 1});
  EXPECT_EQ(px(img, 20, 20)[0], 0);
  EXPECT_EQ(px(img, 20, 20)[2], 255);
  EXPECT_EQ(px(img, 80, 80)[0], 255); // outside the hypotenuse
}

TEST(SketchRasterTest, OverlappingSegmentsOfOneStrokeDoNotDoubleBlend) {
  auto img = rasterize_sketch({stroke({{10, 50}, {50, 50}, {10, 50}}, {0, 0, 0, 0.5f}, 6.0f)}, rect{{0, 0}, {100, 100}}, 100, {1, 1, 1, 1});
  int v = px(img, 30, 50)[0];
  EXPECT_NEAR(v, 128, 3); // one 50% layer over white, not two
}

TEST(SketchRasterTest, DashedStrokeHasGaps) {
  auto prim = stroke({{0, 50}, {200, 50}}, {0, 0, 0, 1}, 3.0f);
  prim.dash = 1;
  auto img = rasterize_sketch({prim}, rect{{0, 0}, {200, 100}}, 200, {1, 1, 1, 1});
  int dark = 0, light = 0;
  for (int x = 0; x < 200; ++x)
    (px(img, x, 50)[0] < 128 ? dark : light)++;
  EXPECT_GT(dark, 40);
  EXPECT_GT(light, 40);
}

TEST(SketchRasterTest, DeterministicPixels) {
  std::vector<sketch_prim> prims{stroke({{5, 5}, {90, 70}, {20, 95}}, {0.2f, 0.4f, 0.8f, 1}, 5.0f)};
  auto a = rasterize_sketch(prims, rect{{0, 0}, {100, 100}}, 120, {1, 1, 1, 1});
  auto b = rasterize_sketch(prims, rect{{0, 0}, {100, 100}}, 120, {1, 1, 1, 1});
  EXPECT_EQ(a.rgba, b.rgba);
}

TEST(SketchRasterTest, TextDrawsPixelsWithFontAndUnderlineWithout) {
  sketch_prim t;
  t.type = sketch_prim::kind::Text;
  t.points = {{10, 10}};
  t.color = {0, 0, 0, 1};
  t.text = "Hi";
  t.font_size = 40;
  auto no_font = rasterize_sketch({t}, rect{{0, 0}, {100, 100}}, 100, {1, 1, 1, 1});
  int dark = 0;
  for (std::size_t i = 0; i < no_font.rgba.size(); i += 4)
    dark += no_font.rgba[i] < 200;
  EXPECT_GT(dark, 0);
#ifdef SKETCH_TEST_FONT
  if (sketch_raster_load_font(SKETCH_TEST_FONT)) {
    auto img = rasterize_sketch({t}, rect{{0, 0}, {100, 100}}, 100, {1, 1, 1, 1});
    int ink = 0;
    for (std::size_t i = 0; i < img.rgba.size(); i += 4)
      ink += img.rgba[i] < 128;
    EXPECT_GT(ink, 30);
    EXPECT_TRUE(sketch_raster_has_font());
  }
#endif
}
