// MIT License © 2026 Binary Dice Games
#include "src/math/polygon.hpp"

#include <gtest/gtest.h>

#include <cmath>

using namespace bdg::genie;

namespace {

const std::vector<vec2> kL{{0, 0}, {40, 0}, {40, 10}, {10, 10}, {10, 30}, {0, 30}}; // area 600

bool convex(const std::vector<vec2>& ring) {
  bool left = false, right = false;
  for (size_t i = 0; i < ring.size(); ++i) {
    const vec2 a = ring[i], b = ring[(i + 1) % ring.size()], c = ring[(i + 2) % ring.size()];
    const float turn = (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
    left |= turn < 0;
    right |= turn > 0;
  }
  return !(left && right);
}

} // namespace

TEST(PolygonTest, ClosestPointStaysOnTheSegment) {
  EXPECT_EQ(closest_point_on_segment({5, 7}, {0, 0}, {10, 0}), (vec2{5, 0}));
  EXPECT_EQ(closest_point_on_segment({-5, 7}, {0, 0}, {10, 0}), (vec2{0, 0}));
  EXPECT_EQ(closest_point_on_segment({5, 7}, {3, 3}, {3, 3}), (vec2{3, 3}));
  EXPECT_FLOAT_EQ(segment_distance2({5, 7}, {0, 0}, {10, 0}), 49.0f);
}

TEST(PolygonTest, AreaHasTheSignOfTheTurn) {
  EXPECT_FLOAT_EQ(signed_area(kL), 600.0f);
  EXPECT_FLOAT_EQ(signed_area(std::vector<vec2>(kL.rbegin(), kL.rend())), -600.0f);
}

TEST(PolygonTest, ContainsFollowsTheConcaveOutline) {
  EXPECT_TRUE(ring_contains(kL, {5, 25}));
  EXPECT_FALSE(ring_contains(kL, {30, 20}));
  EXPECT_FALSE(ring_contains(kL, {-1, 5}));
}

TEST(PolygonTest, FindsCrossings) {
  EXPECT_FALSE(ring_crosses_itself(kL));
  EXPECT_TRUE(ring_crosses_itself(std::vector<vec2>{{0, 0}, {10, 10}, {10, 0}, {0, 10}}));
  EXPECT_FALSE(ring_crosses_itself(std::vector<vec2>{{0, 0}, {10, 0}, {0, 10}}));
}

TEST(PolygonTest, ConvexPiecesCoverThePolygon) {
  std::vector<vec2> star;
  for (int i = 0; i < 24; ++i) {
    const float a = 6.2831853f * static_cast<float>(i) / 24.0f;
    const float r = i % 2 ? 20.0f : 50.0f;
    star.push_back({r * std::cos(a), r * std::sin(a)});
  }
  std::vector<vec2> round;
  for (int i = 0; i < 30; ++i) {
    const float a = -6.2831853f * static_cast<float>(i) / 30.0f;
    round.push_back({50.0f * std::cos(a), 50.0f * std::sin(a)});
  }
  for (const std::vector<vec2>& ring : {kL, star, round}) {
    const auto pieces = convex_pieces(ring);
    ASSERT_FALSE(pieces.empty());
    float area = 0.0f;
    for (const auto& piece : pieces) {
      EXPECT_LE(piece.size(), 8u);
      EXPECT_TRUE(convex(piece));
      area += std::abs(signed_area(piece));
    }
    EXPECT_NEAR(area, std::abs(signed_area(ring)), 0.01f * area);
  }
  EXPECT_EQ(convex_pieces(kL).size(), 2u);
  EXPECT_TRUE(convex_pieces({{0, 0}, {1, 1}}).empty());
}
