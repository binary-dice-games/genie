// MIT License © 2026 Binary Dice Games
/// @file test_alpha_trace.cpp
/// @brief Tests of the alpha outline tracer (spec/50_light_occlusion/DESIGN.md 3.2.1).
#include "src/editor/alpha_trace.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace genie = bdg::genie;

namespace {

std::vector<uint8_t> image(int w, int h, const std::function<bool(int, int)>& opaque) {
  std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4, 0);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
      if (opaque(x, y))
        px[(static_cast<size_t>(y) * w + x) * 4 + 3] = 255;
  return px;
}

float area(const std::vector<genie::vec2>& p) {
  float s = 0;
  for (size_t i = 0; i < p.size(); ++i) {
    const auto& a = p[i];
    const auto& b = p[(i + 1) % p.size()];
    s += a.x * b.y - b.x * a.y;
  }
  return s * 0.5f;
}

} // namespace

TEST(AlphaTrace, SquareTracesToItsFourCorners) {
  auto px = image(16, 16, [](int x, int y) { return x >= 4 && x < 12 && y >= 3 && y < 11; });
  auto poly = genie::trace_alpha(px.data(), 16, 16, 64);
  ASSERT_EQ(poly.size(), 4u);
  float min_x = 99, max_x = -99, min_y = 99, max_y = -99;
  for (auto p : poly) {
    min_x = std::min(min_x, p.x);
    max_x = std::max(max_x, p.x);
    min_y = std::min(min_y, p.y);
    max_y = std::max(max_y, p.y);
  }
  EXPECT_FLOAT_EQ(min_x, 4);
  EXPECT_FLOAT_EQ(max_x, 12);
  EXPECT_FLOAT_EQ(min_y, 3);
  EXPECT_FLOAT_EQ(max_y, 11);
  EXPECT_GT(area(poly), 0.0f); // clockwise on screen
}

TEST(AlphaTrace, EmptyImageTracesNothing) {
  auto px = image(8, 8, [](int, int) { return false; });
  EXPECT_TRUE(genie::trace_alpha(px.data(), 8, 8, 32).empty());
  EXPECT_TRUE(genie::trace_alpha(nullptr, 8, 8, 32).empty());
}

TEST(AlphaTrace, ThresholdDecidesWhatIsOpaque) {
  std::vector<uint8_t> px(8 * 8 * 4, 0);
  for (int y = 2; y < 6; ++y)
    for (int x = 2; x < 6; ++x)
      px[(y * 8 + x) * 4 + 3] = 100; // ~0.39
  EXPECT_TRUE(genie::trace_alpha(px.data(), 8, 8, 32, 0.5f).empty());
  EXPECT_EQ(genie::trace_alpha(px.data(), 8, 8, 32, 0.3f).size(), 4u);
}

TEST(AlphaTrace, CircleIsSimplifiedWithinTolerance) {
  auto px = image(64, 64, [](int x, int y) {
    const float dx = x + 0.5f - 32, dy = y + 0.5f - 32;
    return dx * dx + dy * dy <= 28.0f * 28.0f;
  });
  auto poly = genie::trace_alpha(px.data(), 64, 64, 256, 0.5f, 1.5f);
  ASSERT_GE(poly.size(), 8u);
  EXPECT_LE(poly.size(), 40u);
  // Every vertex lies on the staircase, within a pixel or so of the circle.
  for (auto p : poly)
    EXPECT_NEAR(std::hypot(p.x - 32, p.y - 32), 28.0f, 1.6f);
  const float expected = 3.14159f * 28 * 28;
  EXPECT_NEAR(area(poly), expected, expected * 0.06f);
}

TEST(AlphaTrace, ZeroToleranceKeepsEveryCorner) {
  // An L shape: six corners regardless of tolerance 0.
  auto px = image(16, 16, [](int x, int y) { return (x < 4 && y < 12) || (y >= 8 && y < 12 && x < 12); });
  EXPECT_EQ(genie::trace_alpha(px.data(), 16, 16, 64, 0.5f, 0.0f).size(), 6u);
}

TEST(AlphaTrace, RingIgnoresTheHoleAndLargestRegionWins) {
  auto px = image(32, 32, [](int x, int y) {
    const bool outer = x >= 2 && x < 22 && y >= 2 && y < 22;
    const bool hole = x >= 8 && x < 16 && y >= 8 && y < 16;
    const bool speck = x >= 28 && x < 30 && y >= 28 && y < 30;
    return (outer && !hole) || speck;
  });
  auto poly = genie::trace_alpha(px.data(), 32, 32, 128);
  ASSERT_EQ(poly.size(), 4u);
  EXPECT_NEAR(area(poly), 400.0f, 1e-3f);
}
