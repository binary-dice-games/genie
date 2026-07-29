// MIT License © 2026 Binary Dice Games
#include "src/math/random.hpp"

#include <gtest/gtest.h>

using namespace bdg::genie;

TEST(SeededRngTest, NextFloatStaysWithinRange) {
  seeded_rng rng(1234);
  for (int i = 0; i < 1000; ++i) {
    float v = rng.next_float(2.0f, 5.0f);
    EXPECT_GE(v, 2.0f);
    EXPECT_LE(v, 5.0f);
  }
}

TEST(SeededRngTest, NextReadsFromVec2MinMax) {
  seeded_rng rng(42);
  for (int i = 0; i < 1000; ++i) {
    float v = rng.next(vec2{-1.0f, 1.0f});
    EXPECT_GE(v, -1.0f);
    EXPECT_LE(v, 1.0f);
  }
}

TEST(SeededRngTest, SwapsInvertedRange) {
  seeded_rng rng(7);
  for (int i = 0; i < 1000; ++i) {
    float v = rng.next_float(5.0f, 2.0f); // min > max
    EXPECT_GE(v, 2.0f);
    EXPECT_LE(v, 5.0f);
  }
}

TEST(SeededRngTest, SameSeedProducesIdenticalSequence) {
  seeded_rng a(999);
  seeded_rng b(999);
  for (int i = 0; i < 50; ++i)
    EXPECT_FLOAT_EQ(a.next_float(0.0f, 100.0f), b.next_float(0.0f, 100.0f));
}

TEST(SeededRngTest, DifferentSeedsLikelyDiverge) {
  seeded_rng a(1);
  seeded_rng b(2);
  bool any_different = false;
  for (int i = 0; i < 20; ++i) {
    if (a.next_float(0.0f, 1000000.0f) != b.next_float(0.0f, 1000000.0f))
      any_different = true;
  }
  EXPECT_TRUE(any_different);
}
