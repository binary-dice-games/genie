// MIT License © 2026 Binary Dice Games
/// @file test_letterbox.cpp
#include <gtest/gtest.h>

#include "src/math/letterbox.hpp"

using bdg::genie::fit_aspect;
using bdg::genie::rect;

namespace {

void expect_rect(const rect& r, float x0, float y0, float x1, float y1) {
  EXPECT_FLOAT_EQ(r.min.x, x0);
  EXPECT_FLOAT_EQ(r.min.y, y0);
  EXPECT_FLOAT_EQ(r.max.x, x1);
  EXPECT_FLOAT_EQ(r.max.y, y1);
}

constexpr float kWide = 16.0f / 9.0f;

TEST(LetterboxTest, MatchingAspectFillsTheArea) {
  expect_rect(fit_aspect({1280.0f, 720.0f}, kWide), 0, 0, 1280, 720);
}

TEST(LetterboxTest, WiderAreaGetsBarsAtTheSides) {
  expect_rect(fit_aspect({1600.0f, 450.0f}, kWide), 400, 0, 1200, 450);
}

TEST(LetterboxTest, TallerAreaGetsBarsAboveAndBelow) {
  expect_rect(fit_aspect({640.0f, 800.0f}, kWide), 0, 220, 640, 580);
}

TEST(LetterboxTest, NoAspectOrEmptyAreaIsLeftAlone) {
  expect_rect(fit_aspect({300.0f, 200.0f}, 0.0f), 0, 0, 300, 200);
  expect_rect(fit_aspect({0.0f, 200.0f}, kWide), 0, 0, 0, 200);
}

} // namespace
