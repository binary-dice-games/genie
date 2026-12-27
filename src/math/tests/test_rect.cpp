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
