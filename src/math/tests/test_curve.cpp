// MIT License © 2026 Binary Dice Games
#include "src/math/curve.hpp"

#include <gtest/gtest.h>

#include <vector>

using namespace bdg::genie;

TEST(FloatCurveTest, EmptyCurveEvaluatesToZero) {
  float_curve curve(std::span<const vec2>{}, curve_interpolation::linear);
  EXPECT_FLOAT_EQ(curve.evaluate(1.0f), 0.0f);
}

TEST(FloatCurveTest, ClampsExtrapolationBeforeFirstAndAfterLast) {
  std::vector<vec2> keys{{1.0f, 10.0f}, {3.0f, 30.0f}};
  float_curve curve(keys, curve_interpolation::linear);
  EXPECT_FLOAT_EQ(curve.evaluate(0.0f), 10.0f);
  EXPECT_FLOAT_EQ(curve.evaluate(5.0f), 30.0f);
}

TEST(FloatCurveTest, LinearInterpolatesBetweenKeyframes) {
  std::vector<vec2> keys{{0.0f, 0.0f}, {2.0f, 10.0f}};
  float_curve curve(keys, curve_interpolation::linear);
  EXPECT_FLOAT_EQ(curve.evaluate(1.0f), 5.0f);
  EXPECT_FLOAT_EQ(curve.evaluate(0.5f), 2.5f);
}

TEST(FloatCurveTest, StepHoldsLowerKeyframeUntilNext) {
  std::vector<vec2> keys{{0.0f, 1.0f}, {2.0f, 2.0f}, {4.0f, 3.0f}};
  float_curve curve(keys, curve_interpolation::step);
  EXPECT_FLOAT_EQ(curve.evaluate(0.0f), 1.0f);
  EXPECT_FLOAT_EQ(curve.evaluate(1.9f), 1.0f);
  EXPECT_FLOAT_EQ(curve.evaluate(2.0f), 2.0f);
  EXPECT_FLOAT_EQ(curve.evaluate(3.9f), 2.0f);
  EXPECT_FLOAT_EQ(curve.evaluate(4.0f), 3.0f);
}

TEST(Color4CurveTest, EmptyCurveEvaluatesToIdentity) {
  color4_curve curve(std::span<const color_curve_key>{}, curve_interpolation::linear);
  color4 c = curve.evaluate_or_identity(1.0f);
  EXPECT_FLOAT_EQ(c.r, 1.0f);
  EXPECT_FLOAT_EQ(c.g, 1.0f);
  EXPECT_FLOAT_EQ(c.b, 1.0f);
  EXPECT_FLOAT_EQ(c.a, 1.0f);
}

TEST(Color4CurveTest, LinearInterpolatesBetweenKeyframes) {
  std::vector<color_curve_key> keys{{0.0f, 1.0f, 0.0f, 0.0f, 1.0f}, {2.0f, 0.0f, 0.0f, 1.0f, 1.0f}};
  color4_curve curve(keys, curve_interpolation::linear);
  color4 mid = curve.evaluate_or_identity(1.0f);
  EXPECT_FLOAT_EQ(mid.r, 0.5f);
  EXPECT_FLOAT_EQ(mid.g, 0.0f);
  EXPECT_FLOAT_EQ(mid.b, 0.5f);
  EXPECT_FLOAT_EQ(mid.a, 1.0f);
}

TEST(Color4CurveTest, StepHoldsLowerKeyframeUntilNext) {
  std::vector<color_curve_key> keys{{0.0f, 1.0f, 0.0f, 0.0f, 1.0f}, {3.0f, 0.0f, 1.0f, 0.0f, 1.0f}};
  color4_curve curve(keys, curve_interpolation::step);
  color4 before = curve.evaluate_or_identity(2.9f);
  EXPECT_FLOAT_EQ(before.r, 1.0f);
  EXPECT_FLOAT_EQ(before.g, 0.0f);
  color4 after = curve.evaluate_or_identity(3.0f);
  EXPECT_FLOAT_EQ(after.r, 0.0f);
  EXPECT_FLOAT_EQ(after.g, 1.0f);
}
