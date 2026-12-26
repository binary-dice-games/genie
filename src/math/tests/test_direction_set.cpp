// MIT License © 2026 Binary Dice Games
/// @file test_direction_set.cpp
/// @brief Direction names and slot filling (spec/64_directional_sprites).
#include <gtest/gtest.h>

#include "src/math/direction_set.hpp"

#include <string>
#include <vector>

namespace genie = bdg::genie;

namespace {

std::vector<int> filled(std::initializer_list<int> members, bool mirror = false) {
  uint8_t bits = 0;
  for (const int m : members)
    bits = static_cast<uint8_t>(bits | 1u << m);
  std::vector<int> out;
  // A mirrored slot reads as -1 - slot.
  for (const auto& s : genie::fill_direction_slots(bits, mirror))
    out.push_back(s.mirrored ? -1 - s.slot : s.slot);
  return out;
}

} // namespace

TEST(DirectionSet, LongestDirectionIsSplitOff) {
  for (int slot = 0; slot < 8; ++slot) {
    const std::string name = "hero_walk-" + std::string{genie::kDirectionNames[static_cast<size_t>(slot)]};
    const auto split = genie::split_direction(name);
    ASSERT_TRUE(split) << name;
    EXPECT_EQ(split->first, "hero_walk");
    EXPECT_EQ(split->second, slot);
  }
  EXPECT_EQ(genie::split_direction("go-up-up-left")->first, "go-up");
  EXPECT_FALSE(genie::split_direction("arrow_down"));
  EXPECT_FALSE(genie::split_direction("sit-down-01"));
  EXPECT_FALSE(genie::split_direction("down"));
  EXPECT_FALSE(genie::split_direction("-down"));
  EXPECT_FALSE(genie::split_direction("meltdown"));
}

TEST(DirectionSet, MissingSlotsTakeTheNearestMember) {
  EXPECT_EQ(filled({0, 1, 2, 3, 4, 5, 6, 7}), (std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7}));
  EXPECT_EQ(filled({0, 2, 4, 6}), (std::vector<int>{0, 2, 2, 4, 4, 6, 6, 0}));
  EXPECT_EQ(filled({1, 3, 5, 7}), (std::vector<int>{7, 1, 1, 3, 3, 5, 5, 7}));
  EXPECT_EQ(filled({2, 6}), (std::vector<int>{6, 2, 2, 2, 2, 6, 6, 6}));
  EXPECT_EQ(filled({}), (std::vector<int>(8, -1)));
}

TEST(DirectionSet, MirroringComesFirst) {
  // As if "left" had been drawn: the diagonals choose from all four.
  EXPECT_EQ(filled({0, 2, 4}, true), (std::vector<int>{0, 2, 2, 4, 4, -1 - 2, -1 - 2, 0}));
  EXPECT_EQ(filled({0, 1, 2, 3, 4}, true), (std::vector<int>{0, 1, 2, 3, 4, -1 - 3, -1 - 2, -1 - 1}));
}
