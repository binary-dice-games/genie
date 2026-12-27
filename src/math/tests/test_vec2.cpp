// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/vec2.hpp"

#include <vector>

using bdg::genie::vec2;

TEST(Vec2Test, ArithmeticOperators) {
  vec2 a{1.0f, 2.0f};
  vec2 b{3.0f, 4.0f};

  EXPECT_EQ(a + b, (vec2{4.0f, 6.0f}));
  EXPECT_EQ(a - b, (vec2{-2.0f, -2.0f}));
  EXPECT_EQ(a * b, (vec2{3.0f, 8.0f}));
  EXPECT_EQ(a / b, (vec2{1.0f / 3.0f, 0.5f}));
  EXPECT_EQ(a * 2.0f, (vec2{2.0f, 4.0f}));
  EXPECT_EQ(2.0f * a, (vec2{2.0f, 4.0f}));
  EXPECT_EQ(a / 2.0f, (vec2{0.5f, 1.0f}));
}

TEST(Vec2Test, CompoundAssignmentOperators) {
  vec2 a{1.0f, 2.0f};
  a += vec2{1.0f, 1.0f};
  EXPECT_EQ(a, (vec2{2.0f, 3.0f}));

  a -= vec2{1.0f, 1.0f};
  EXPECT_EQ(a, (vec2{1.0f, 2.0f}));

  a *= 3.0f;
  EXPECT_EQ(a, (vec2{3.0f, 6.0f}));

  a /= 3.0f;
  EXPECT_EQ(a, (vec2{1.0f, 2.0f}));
}

TEST(Vec2Test, DotLengthNormalized) {
  vec2 v{3.0f, 4.0f};

  EXPECT_FLOAT_EQ(v.dot(v), 25.0f);
  EXPECT_FLOAT_EQ(v.length(), 5.0f);

  vec2 n = v.normalized();
  EXPECT_FLOAT_EQ(n.x, 0.6f);
  EXPECT_FLOAT_EQ(n.y, 0.8f);
  EXPECT_FLOAT_EQ(n.length(), 1.0f);
}

namespace {
std::vector<vec2> MakePoints(int count, float offset = 0.0f) {
  std::vector<vec2> points;
  points.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    points.push_back({static_cast<float>(i) + 1.0f + offset,
                       static_cast<float>(-2 * i - 1) + offset});
  }
  return points;
}
} // namespace
