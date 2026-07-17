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

class Vec2BatchTest : public ::testing::TestWithParam<int> {};

TEST_P(Vec2BatchTest, AddBatchMatchesScalarLoop) {
  std::vector<vec2> a = MakePoints(GetParam());
  std::vector<vec2> b = MakePoints(GetParam(), /*offset=*/10.0f);
  std::vector<vec2> result(a.size());

  bdg::genie::add_batch(a.data(), b.data(), result.data(), a.size());

  for (std::size_t i = 0; i < a.size(); ++i) {
    EXPECT_EQ(result[i], a[i] + b[i]) << "index " << i;
  }
}

TEST_P(Vec2BatchTest, SubBatchMatchesScalarLoop) {
  std::vector<vec2> a = MakePoints(GetParam());
  std::vector<vec2> b = MakePoints(GetParam(), /*offset=*/10.0f);
  std::vector<vec2> result(a.size());

  bdg::genie::sub_batch(a.data(), b.data(), result.data(), a.size());

  for (std::size_t i = 0; i < a.size(); ++i) {
    EXPECT_EQ(result[i], a[i] - b[i]) << "index " << i;
  }
}

TEST_P(Vec2BatchTest, ScaleBatchMatchesScalarLoop) {
  std::vector<vec2> in = MakePoints(GetParam());
  std::vector<vec2> result(in.size());

  bdg::genie::scale_batch(in.data(), 2.5f, result.data(), in.size());

  for (std::size_t i = 0; i < in.size(); ++i) {
    EXPECT_EQ(result[i], in[i] * 2.5f) << "index " << i;
  }
}

TEST_P(Vec2BatchTest, DotBatchMatchesScalarLoop) {
  std::vector<vec2> a = MakePoints(GetParam());
  std::vector<vec2> b = MakePoints(GetParam(), /*offset=*/10.0f);
  std::vector<float> result(a.size());

  bdg::genie::dot_batch(a.data(), b.data(), result.data(), a.size());

  for (std::size_t i = 0; i < a.size(); ++i) {
    EXPECT_FLOAT_EQ(result[i], a[i].dot(b[i])) << "index " << i;
  }
}

TEST_P(Vec2BatchTest, LengthBatchMatchesScalarLoop) {
  std::vector<vec2> in = MakePoints(GetParam());
  std::vector<float> result(in.size());

  bdg::genie::length_batch(in.data(), result.data(), in.size());

  for (std::size_t i = 0; i < in.size(); ++i) {
    EXPECT_FLOAT_EQ(result[i], in[i].length()) << "index " << i;
  }
}

TEST_P(Vec2BatchTest, NormalizeBatchMatchesScalarLoop) {
  std::vector<vec2> in = MakePoints(GetParam());
  std::vector<vec2> result(in.size());

  bdg::genie::normalize_batch(in.data(), result.data(), in.size());

  for (std::size_t i = 0; i < in.size(); ++i) {
    vec2 expected = in[i].normalized();
    EXPECT_FLOAT_EQ(result[i].x, expected.x) << "index " << i;
    EXPECT_FLOAT_EQ(result[i].y, expected.y) << "index " << i;
  }
}

INSTANTIATE_TEST_SUITE_P(VariousCounts, Vec2BatchTest,
                          ::testing::Values(0, 1, 2, 3, 4, 5, 7, 16));
