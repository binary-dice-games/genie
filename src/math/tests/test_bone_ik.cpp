// MIT License © 2026 Binary Dice Games
/// @file test_bone_ik.cpp
#include "src/math/bone_ik.hpp"
#include "src/math/transform2d.hpp"

#include <gtest/gtest.h>

using bdg::genie::bone_aim;
using bdg::genie::ik_joint;
using bdg::genie::transform2d;
using bdg::genie::vec2;

namespace {
constexpr float kPiF = 3.14159265358979f;
}

TEST(BoneIk, AimHandlesNonUniformAndMirroredScale) {
  for (const vec2 scale : {vec2{1.0f, 1.0f}, vec2{2.0f, 0.5f}, vec2{-1.0f, 1.0f}}) {
    const vec2 origin{10.0f, 5.0f}, tip{4.0f, 3.0f}, target{-7.0f, 40.0f};
    const auto angle = bone_aim(origin, scale, tip, target, 0.0f);
    ASSERT_TRUE(angle);
    const vec2 aimed = transform2d::from_trs(origin, *angle, scale).apply(tip) - origin;
    const vec2 wanted = target - origin;
    EXPECT_NEAR(aimed.x * wanted.y - aimed.y * wanted.x, 0.0f, 1e-2f);
    EXPECT_GT(aimed.dot(wanted), 0.0f);
  }
}

TEST(BoneIk, AimStaysNearThePreviousAngle) {
  const auto angle = bone_aim({0, 0}, {1, 1}, {1, 0}, {0, 1}, 4.0f * kPiF);
  ASSERT_TRUE(angle);
  EXPECT_NEAR(*angle, 4.5f * kPiF, 1e-4f);
}

TEST(BoneIk, AimRefusesZeroLength) {
  EXPECT_FALSE(bone_aim({0, 0}, {1, 1}, {0, 0}, {1, 1}, 0.0f));
  EXPECT_FALSE(bone_aim({2, 2}, {1, 1}, {1, 0}, {2, 2}, 0.0f));
}

TEST(BoneIk, JointKeepsLengthsAndBendSide) {
  const vec2 root{0, 0}, joint{5, 5}, tip{10, 0}, target{6, 2};
  const auto moved = ik_joint(root, joint, tip, target);
  ASSERT_TRUE(moved);
  EXPECT_NEAR((*moved - root).length(), (joint - root).length(), 1e-3f);
  EXPECT_NEAR((target - *moved).length(), (tip - joint).length(), 1e-3f);
  EXPECT_GT(moved->y, 0.0f) << "the elbow stays on its side";
}

TEST(BoneIk, UnreachableTargetStraightensTheChain) {
  const auto moved = ik_joint({0, 0}, {5, 5}, {10, 0}, {100, 0});
  ASSERT_TRUE(moved);
  EXPECT_NEAR(moved->y, 0.0f, 1e-3f);
  EXPECT_NEAR(moved->x, std::sqrt(50.0f), 1e-3f);
}
