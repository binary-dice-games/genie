// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/color.hpp"

using bdg::genie::color3;
using bdg::genie::color4;

// Test values below are exact binary fractions (denominators that are
// powers of two), so every arithmetic result below is bit-exact and safe
// to compare with EXPECT_EQ -- no floating-point rounding to worry about.

TEST(Color3Test, DefaultConstructionIsZero) {
  color3 c;
  EXPECT_EQ(c, (color3{0.0f, 0.0f, 0.0f}));
}

TEST(Color3Test, ArithmeticOperators) {
  color3 a{0.25f, 0.5f, 0.75f};
  color3 b{0.5f, 0.25f, 0.125f};

  EXPECT_EQ(a + b, (color3{0.75f, 0.75f, 0.875f}));
  EXPECT_EQ(a - b, (color3{-0.25f, 0.25f, 0.625f}));
  EXPECT_EQ(a * b, (color3{0.125f, 0.125f, 0.09375f}));
  EXPECT_EQ(a * 2.0f, (color3{0.5f, 1.0f, 1.5f}));
  EXPECT_EQ(2.0f * a, (color3{0.5f, 1.0f, 1.5f}));
  EXPECT_EQ((a * 2.0f) / 2.0f, a);
}

TEST(Color3Test, CompoundAssignmentOperators) {
  color3 c{0.25f, 0.5f, 0.75f};
  c += color3{0.25f, 0.25f, 0.25f};
  EXPECT_EQ(c, (color3{0.5f, 0.75f, 1.0f}));

  c -= color3{0.25f, 0.25f, 0.25f};
  EXPECT_EQ(c, (color3{0.25f, 0.5f, 0.75f}));

  c *= 2.0f;
  EXPECT_EQ(c, (color3{0.5f, 1.0f, 1.5f}));

  c /= 2.0f;
  EXPECT_EQ(c, (color3{0.25f, 0.5f, 0.75f}));
}

TEST(Color4Test, DefaultConstructionIsZero) {
  color4 c;
  EXPECT_EQ(c, (color4{0.0f, 0.0f, 0.0f, 0.0f}));
}

TEST(Color4Test, ArithmeticOperators) {
  color4 a{0.25f, 0.5f, 0.75f, 1.0f};
  color4 b{0.5f, 0.25f, 0.125f, 0.0625f};

  EXPECT_EQ(a + b, (color4{0.75f, 0.75f, 0.875f, 1.0625f}));
  EXPECT_EQ(a - b, (color4{-0.25f, 0.25f, 0.625f, 0.9375f}));
  EXPECT_EQ(a * b, (color4{0.125f, 0.125f, 0.09375f, 0.0625f}));
  EXPECT_EQ(a * 2.0f, (color4{0.5f, 1.0f, 1.5f, 2.0f}));
  EXPECT_EQ(2.0f * a, (color4{0.5f, 1.0f, 1.5f, 2.0f}));
  EXPECT_EQ((a * 2.0f) / 2.0f, a);
}

TEST(Color4Test, CompoundAssignmentOperators) {
  color4 c{0.25f, 0.5f, 0.75f, 1.0f};
  c += color4{0.25f, 0.25f, 0.25f, 0.25f};
  EXPECT_EQ(c, (color4{0.5f, 0.75f, 1.0f, 1.25f}));

  c -= color4{0.25f, 0.25f, 0.25f, 0.25f};
  EXPECT_EQ(c, (color4{0.25f, 0.5f, 0.75f, 1.0f}));

  c *= 2.0f;
  EXPECT_EQ(c, (color4{0.5f, 1.0f, 1.5f, 2.0f}));

  c /= 2.0f;
  EXPECT_EQ(c, (color4{0.25f, 0.5f, 0.75f, 1.0f}));
}
