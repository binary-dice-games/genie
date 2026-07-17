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

class Transform2DBatchTest : public ::testing::TestWithParam<int> {};

TEST_P(Transform2DBatchTest, ApplyBatchMatchesScalarApply) {
  transform2d t = transform2d::from_trs({3.0f, -1.0f}, 0.6f, {1.5f, 0.7f});
  std::vector<vec2> points = MakePoints(GetParam());
  std::vector<vec2> batch_result(points.size());

  t.apply_batch(points.data(), batch_result.data(), points.size());

  for (std::size_t i = 0; i < points.size(); ++i) {
    vec2 expected = t.apply(points[i]);
    EXPECT_FLOAT_EQ(batch_result[i].x, expected.x) << "index " << i;
    EXPECT_FLOAT_EQ(batch_result[i].y, expected.y) << "index " << i;
  }
}

TEST_P(Transform2DBatchTest, ApplyVectorBatchMatchesScalarApplyVector) {
  transform2d t = transform2d::from_trs({3.0f, -1.0f}, 0.6f, {1.5f, 0.7f});
  std::vector<vec2> points = MakePoints(GetParam());
  std::vector<vec2> batch_result(points.size());

  t.apply_vector_batch(points.data(), batch_result.data(), points.size());

  for (std::size_t i = 0; i < points.size(); ++i) {
    vec2 expected = t.apply_vector(points[i]);
    EXPECT_FLOAT_EQ(batch_result[i].x, expected.x) << "index " << i;
    EXPECT_FLOAT_EQ(batch_result[i].y, expected.y) << "index " << i;
  }
}

INSTANTIATE_TEST_SUITE_P(VariousCounts, Transform2DBatchTest,
                          ::testing::Values(0, 1, 2, 3, 4, 5, 7, 16));

TEST(Transform2DTest, ApplyBatchInPlace) {
  transform2d t = transform2d::from_trs({2.0f, 4.0f}, 0.3f, {1.0f, 1.0f});
  std::vector<vec2> points = MakePoints(5);
  std::vector<vec2> expected(points.size());
  for (std::size_t i = 0; i < points.size(); ++i) {
    expected[i] = t.apply(points[i]);
  }

  t.apply_batch(points.data(), points.data(), points.size());

  for (std::size_t i = 0; i < points.size(); ++i) {
    EXPECT_FLOAT_EQ(points[i].x, expected[i].x) << "index " << i;
    EXPECT_FLOAT_EQ(points[i].y, expected[i].y) << "index " << i;
  }
}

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

class Transform2DRectBatchTest : public ::testing::TestWithParam<int> {};

TEST_P(Transform2DRectBatchTest, TransformRectBatchMatchesScalar) {
  transform2d t = transform2d::from_trs({-1.0f, 2.0f}, 0.9f, {0.8f, 1.3f});
  std::vector<rect> rects = MakeRects(GetParam());
  std::vector<rect> batch_result(rects.size());

  t.transform_rect_batch(rects.data(), batch_result.data(), rects.size());

  for (std::size_t i = 0; i < rects.size(); ++i) {
    rect expected = t.transform_rect(rects[i]);
    EXPECT_NEAR(batch_result[i].min.x, expected.min.x, kEps) << "index " << i;
    EXPECT_NEAR(batch_result[i].min.y, expected.min.y, kEps) << "index " << i;
    EXPECT_NEAR(batch_result[i].max.x, expected.max.x, kEps) << "index " << i;
    EXPECT_NEAR(batch_result[i].max.y, expected.max.y, kEps) << "index " << i;
  }
}

INSTANTIATE_TEST_SUITE_P(VariousCounts, Transform2DRectBatchTest,
                          ::testing::Values(0, 1, 2, 3, 5, 8));

TEST(Transform2DTest, InverseRoundTripsAPoint) {
  transform2d t =
      transform2d::from_trs({3.0f, -2.0f}, 0.7f, {1.5f, 0.8f});
  transform2d inv = t.inverse();
  vec2 p{2.0f, 5.0f};

  vec2 round_tripped = inv.apply(t.apply(p));

  EXPECT_NEAR(round_tripped.x, p.x, kEps);
  EXPECT_NEAR(round_tripped.y, p.y, kEps);
}
