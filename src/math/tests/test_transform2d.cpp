// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/transform2d.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using bdg::genie::rect;
using bdg::genie::transform2d;
using bdg::genie::vec2;

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kEps = 1e-4f;
} // namespace

TEST(Transform2DTest, ComposeParentChild) {
  // Parent: rotate 90 degrees, then translate by (10, 0).
  transform2d parent =
      transform2d::from_trs({10.0f, 0.0f}, kPi / 2.0f, {1.0f, 1.0f});
  // Child: translate by (5, 0) only.
  transform2d local = transform2d::from_trs({5.0f, 0.0f}, 0.0f, {1.0f, 1.0f});

  transform2d world = transform2d::compose(parent, local);
  vec2 result = world.apply({0.0f, 0.0f});

  EXPECT_NEAR(result.x, 10.0f, kEps);
  EXPECT_NEAR(result.y, 5.0f, kEps);
}

TEST(Transform2DTest, ApplyVectorIgnoresTranslation) {
  transform2d t = transform2d::from_trs({5.0f, 3.0f}, 0.0f, {1.0f, 1.0f});
  vec2 dir{2.0f, -1.0f};

  vec2 result = t.apply_vector(dir);

  EXPECT_NEAR(result.x, dir.x, kEps);
  EXPECT_NEAR(result.y, dir.y, kEps);
}

namespace {
std::vector<vec2> MakePoints(int count) {
  std::vector<vec2> points;
  points.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    points.push_back({static_cast<float>(i), static_cast<float>(-2 * i + 1)});
  }
  return points;
}
} // namespace

TEST(Transform2DTest, TransformRectMatchesCornerAABB) {
  transform2d t = transform2d::from_trs({4.0f, -2.0f}, 0.5f, {2.0f, 1.5f});
  rect r{{-3.0f, -1.0f}, {5.0f, 2.0f}};

  rect result = t.transform_rect(r);

  // Reference: transform all four corners and take the AABB — the
  // brute-force definition of "world AABB of a rotated rect".
  vec2 corners[4] = {
      t.apply({r.min.x, r.min.y}),
      t.apply({r.max.x, r.min.y}),
      t.apply({r.max.x, r.max.y}),
      t.apply({r.min.x, r.max.y}),
  };
  vec2 expected_min = corners[0];
  vec2 expected_max = corners[0];
  for (const vec2& c : corners) {
    expected_min.x = std::min(expected_min.x, c.x);
    expected_min.y = std::min(expected_min.y, c.y);
    expected_max.x = std::max(expected_max.x, c.x);
    expected_max.y = std::max(expected_max.y, c.y);
  }

  EXPECT_NEAR(result.min.x, expected_min.x, kEps);
  EXPECT_NEAR(result.min.y, expected_min.y, kEps);
  EXPECT_NEAR(result.max.x, expected_max.x, kEps);
  EXPECT_NEAR(result.max.y, expected_max.y, kEps);
}

namespace {
std::vector<rect> MakeRects(int count) {
  std::vector<rect> rects;
  rects.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    float o = static_cast<float>(i);
    rects.push_back({{o, -o - 1.0f}, {o + 2.0f, o + 1.0f}});
  }
  return rects;
}
} // namespace

TEST(Transform2DTest, InverseRoundTripsAPoint) {
  transform2d t =
      transform2d::from_trs({3.0f, -2.0f}, 0.7f, {1.5f, 0.8f});
  transform2d inv = t.inverse();
  vec2 p{2.0f, 5.0f};

  vec2 round_tripped = inv.apply(t.apply(p));

  EXPECT_NEAR(round_tripped.x, p.x, kEps);
  EXPECT_NEAR(round_tripped.y, p.y, kEps);
}
