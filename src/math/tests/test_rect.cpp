// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/rect.hpp"

#include <memory>
#include <vector>

using bdg::genie::ray_hit;
using bdg::genie::rect;
using bdg::genie::vec2;

namespace {
constexpr float kEps = 1e-4f;
} // namespace

TEST(RectTest, IntersectsOverlapping) {
  rect a{{0.0f, 0.0f}, {10.0f, 10.0f}};
  rect b{{5.0f, 5.0f}, {15.0f, 15.0f}};

  EXPECT_TRUE(a.intersects(b));
  EXPECT_TRUE(b.intersects(a));
}

TEST(RectTest, IntersectsTouchingEdge) {
  rect a{{0.0f, 0.0f}, {10.0f, 10.0f}};
  rect b{{10.0f, 0.0f}, {20.0f, 10.0f}};

  EXPECT_TRUE(a.intersects(b));
  EXPECT_TRUE(b.intersects(a));
}

TEST(RectTest, IntersectsDisjoint) {
  rect a{{0.0f, 0.0f}, {10.0f, 10.0f}};
  rect b{{20.0f, 20.0f}, {30.0f, 30.0f}};

  EXPECT_FALSE(a.intersects(b));
  EXPECT_FALSE(b.intersects(a));
}

TEST(RectTest, ContainsInterior) {
  rect r{{0.0f, 0.0f}, {10.0f, 10.0f}};

  EXPECT_TRUE(r.contains({5.0f, 5.0f}));
  EXPECT_FALSE(r.contains({15.0f, 5.0f}));
}

TEST(RectTest, ContainsBoundary) {
  rect r{{0.0f, 0.0f}, {10.0f, 10.0f}};

  EXPECT_TRUE(r.contains({0.0f, 0.0f}));
  EXPECT_TRUE(r.contains({10.0f, 10.0f}));
  EXPECT_TRUE(r.contains({0.0f, 10.0f}));
}

namespace {
std::vector<rect> MakeRects(int count) {
  // A mix of overlapping, edge-touching, and disjoint rects relative to
  // the {0,0}-{10,10} query rect used below.
  std::vector<rect> rects;
  for (int i = 0; i < count; ++i) {
    float o = static_cast<float>(i) * 3.0f;
    rects.push_back({{-5.0f + o, -5.0f + o}, {5.0f + o, 5.0f + o}});
  }
  return rects;
}

std::vector<vec2> MakePointsForContains(int count) {
  std::vector<vec2> points;
  for (int i = 0; i < count; ++i) {
    float o = static_cast<float>(i) * 3.0f;
    points.push_back({o, 10.0f - o});
  }
  return points;
}
} // namespace

class RectIntersectsBatchTest : public ::testing::TestWithParam<int> {};

TEST_P(RectIntersectsBatchTest, MatchesScalarLoop) {
  rect query{{0.0f, 0.0f}, {10.0f, 10.0f}};
  std::vector<rect> rects = MakeRects(GetParam());
  // std::vector<bool> is bit-packed and has no contiguous data(), so it
  // can't back a bool* API — use a plain heap array instead.
  auto result = std::make_unique<bool[]>(rects.size() > 0 ? rects.size() : 1);

  bdg::genie::intersects_batch(query, rects.data(), result.get(),
                                rects.size());

  for (std::size_t i = 0; i < rects.size(); ++i) {
    EXPECT_EQ(result[i], query.intersects(rects[i])) << "index " << i;
  }
}

INSTANTIATE_TEST_SUITE_P(VariousCounts, RectIntersectsBatchTest,
                          ::testing::Values(0, 1, 2, 3, 5, 8));

class RectContainsBatchTest : public ::testing::TestWithParam<int> {};

TEST_P(RectContainsBatchTest, MatchesScalarLoop) {
  rect r{{0.0f, 0.0f}, {10.0f, 10.0f}};
  std::vector<vec2> points = MakePointsForContains(GetParam());
  auto result = std::make_unique<bool[]>(points.size() > 0 ? points.size() : 1);

  bdg::genie::contains_batch(r, points.data(), result.get(), points.size());

  for (std::size_t i = 0; i < points.size(); ++i) {
    EXPECT_EQ(result[i], r.contains(points[i])) << "index " << i;
  }
}

INSTANTIATE_TEST_SUITE_P(VariousCounts, RectContainsBatchTest,
                          ::testing::Values(0, 1, 2, 3, 5, 8));

TEST(RectTest, IntersectRayHitsThrough) {
  rect r{{5.0f, 0.0f}, {10.0f, 10.0f}};
  // Horizontal segment from x=0 to x=20 at y=5, passing straight through.
  ray_hit hit = r.intersect_ray({0.0f, 5.0f}, {20.0f, 0.0f});

  ASSERT_TRUE(hit.hit);
  EXPECT_NEAR(hit.in_point.x, 5.0f, kEps);
  EXPECT_NEAR(hit.in_point.y, 5.0f, kEps);
  EXPECT_NEAR(hit.out_point.x, 10.0f, kEps);
  EXPECT_NEAR(hit.out_point.y, 5.0f, kEps);
}

TEST(RectTest, IntersectRayMisses) {
  rect r{{5.0f, 5.0f}, {10.0f, 10.0f}};
  // Horizontal segment at y=0 never reaches the rect's y range.
  ray_hit hit = r.intersect_ray({0.0f, 0.0f}, {20.0f, 0.0f});

  EXPECT_FALSE(hit.hit);
}

TEST(RectTest, IntersectRayStartsInside) {
  rect r{{0.0f, 0.0f}, {10.0f, 10.0f}};
  ray_hit hit = r.intersect_ray({5.0f, 5.0f}, {20.0f, 0.0f});

  ASSERT_TRUE(hit.hit);
  // Entry clamps to the segment's own start, since the origin is already
  // inside the rect.
  EXPECT_NEAR(hit.in_point.x, 5.0f, kEps);
  EXPECT_NEAR(hit.in_point.y, 5.0f, kEps);
  EXPECT_NEAR(hit.out_point.x, 10.0f, kEps);
  EXPECT_NEAR(hit.out_point.y, 5.0f, kEps);
}

TEST(RectTest, IntersectRaySegmentTooShort) {
  rect r{{20.0f, 0.0f}, {30.0f, 10.0f}};
  // The rect is beyond the end of this segment (dir only reaches x=10).
  ray_hit hit = r.intersect_ray({0.0f, 5.0f}, {10.0f, 0.0f});

  EXPECT_FALSE(hit.hit);
}

TEST(RectTest, IntersectRayAxisAligned) {
  rect r{{0.0f, 5.0f}, {10.0f, 15.0f}};
  // Vertical segment (dir.x == 0) crossing the rect.
  ray_hit hit = r.intersect_ray({5.0f, 0.0f}, {0.0f, 20.0f});

  ASSERT_TRUE(hit.hit);
  EXPECT_NEAR(hit.in_point.y, 5.0f, kEps);
  EXPECT_NEAR(hit.out_point.y, 15.0f, kEps);
}

namespace {
std::vector<rect> MakeRayRects(int count) {
  // A diagonal line of rects that a ray along y=x will pass through some
  // of, at increasing distance, so batches of various sizes mix hits and
  // misses.
  std::vector<rect> rects;
  for (int i = 0; i < count; ++i) {
    float o = static_cast<float>(i) * 4.0f;
    rects.push_back({{o, o}, {o + 2.0f, o + 2.0f}});
  }
  return rects;
}
} // namespace

class RectIntersectRayBatchTest : public ::testing::TestWithParam<int> {};

TEST_P(RectIntersectRayBatchTest, MatchesScalarLoop) {
  vec2 origin{-1.0f, -1.0f};
  vec2 dir{15.0f, 15.0f};
  std::vector<rect> rects = MakeRayRects(GetParam());
  std::vector<ray_hit> result(rects.size());

  bdg::genie::intersect_ray_batch(origin, dir, rects.data(), result.data(),
                                   rects.size());

  for (std::size_t i = 0; i < rects.size(); ++i) {
    ray_hit expected = rects[i].intersect_ray(origin, dir);
    EXPECT_EQ(result[i].hit, expected.hit) << "index " << i;
    if (expected.hit) {
      EXPECT_NEAR(result[i].in_point.x, expected.in_point.x, kEps)
          << "index " << i;
      EXPECT_NEAR(result[i].in_point.y, expected.in_point.y, kEps)
          << "index " << i;
      EXPECT_NEAR(result[i].out_point.x, expected.out_point.x, kEps)
          << "index " << i;
      EXPECT_NEAR(result[i].out_point.y, expected.out_point.y, kEps)
          << "index " << i;
    }
  }
}

INSTANTIATE_TEST_SUITE_P(VariousCounts, RectIntersectRayBatchTest,
                          ::testing::Values(0, 1, 2, 3, 5, 8));

namespace {
std::vector<rect> MakeRectsForPointContains(int count) {
  // Overlapping rects of growing size, all centered near the query point
  // below, so a click point falls inside some and outside others.
  std::vector<rect> rects;
  for (int i = 0; i < count; ++i) {
    float half = static_cast<float>(i) + 1.0f;
    rects.push_back({{5.0f - half, 5.0f - half}, {5.0f + half, 5.0f + half}});
  }
  return rects;
}
} // namespace

class RectContainsPointBatchTest : public ::testing::TestWithParam<int> {};

TEST_P(RectContainsPointBatchTest, MatchesScalarLoop) {
  vec2 point{4.5f, 5.5f};
  std::vector<rect> rects = MakeRectsForPointContains(GetParam());
  auto result = std::make_unique<bool[]>(rects.size() > 0 ? rects.size() : 1);

  bdg::genie::contains_batch(rects.data(), point, result.get(), rects.size());

  for (std::size_t i = 0; i < rects.size(); ++i) {
    EXPECT_EQ(result[i], rects[i].contains(point)) << "index " << i;
  }
}

INSTANTIATE_TEST_SUITE_P(VariousCounts, RectContainsPointBatchTest,
                          ::testing::Values(0, 1, 2, 3, 5, 8));
