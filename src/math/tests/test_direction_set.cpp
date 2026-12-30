// MIT License © 2026 Binary Dice Games
/// @file test_direction_set.cpp
/// @brief Direction names and slot filling (spec/64_directional_sprites).
#include <gtest/gtest.h>

#include "src/math/direction_set.hpp"

#include <numeric>
#include <string>
#include <vector>

namespace genie = bdg::genie;

namespace {

std::vector<int> filled(std::initializer_list<int> members, bool mirror = false) {
  uint16_t bits = 0;
  for (const int m : members)
    bits = static_cast<uint16_t>(bits | 1u << m);
  std::vector<int> out;
  // A mirrored slot reads as -1 - slot.
  for (const auto& s : genie::fill_direction_slots(bits, mirror))
    out.push_back(s.mirrored ? -1 - s.slot : s.slot);
  return out;
}

/// Every other slot of @p slots: those of the eight whole directions.
std::vector<int> eighths(const std::vector<int>& slots) {
  std::vector<int> out;
  for (size_t i = 0; i < slots.size(); i += 2)
    out.push_back(slots[i]);
  return out;
}

} // namespace

TEST(DirectionSet, LongestDirectionIsSplitOff) {
  for (int slot = 0; slot < genie::kDirectionSlots; ++slot) {
    const std::string name = "hero_walk-" + std::string{genie::kDirectionNames[static_cast<size_t>(slot)]};
    const auto split = genie::split_direction(name);
    ASSERT_TRUE(split) << name;
    EXPECT_EQ(split->first, "hero_walk");
    EXPECT_EQ(split->second, slot);
  }
  EXPECT_EQ(genie::split_direction("go-up-up-left")->first, "go-up");
  EXPECT_EQ(genie::split_direction("walk-down-by-right")->first, "walk");
  EXPECT_FALSE(genie::split_direction("arrow_down"));
  EXPECT_FALSE(genie::split_direction("sit-down-01"));
  EXPECT_FALSE(genie::split_direction("down"));
  EXPECT_FALSE(genie::split_direction("-down"));
  EXPECT_FALSE(genie::split_direction("meltdown"));
}

TEST(DirectionSet, MissingSlotsTakeTheNearestMember) {
  std::vector<int> all(16);
  std::iota(all.begin(), all.end(), 0);
  EXPECT_EQ(filled({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}), all);
  EXPECT_EQ(filled({0, 2, 4, 6, 8, 10, 12, 14}),
      (std::vector<int>{0, 2, 2, 4, 4, 6, 6, 8, 8, 10, 10, 12, 12, 14, 14, 0}));
  EXPECT_EQ(filled({0, 4, 8, 12}), (std::vector<int>{0, 0, 4, 4, 4, 4, 8, 8, 8, 8, 12, 12, 12, 12, 0, 0}));
  EXPECT_EQ(eighths(filled({2, 6, 10, 14})), (std::vector<int>{14, 2, 2, 6, 6, 10, 10, 14}));
  EXPECT_EQ(eighths(filled({4, 12})), (std::vector<int>{12, 4, 4, 4, 4, 12, 12, 12}));
  EXPECT_EQ(filled({}), (std::vector<int>(16, -1)));
}

TEST(DirectionSet, MirroringComesFirst) {
  // As if "left" had been drawn: the diagonals choose from all four.
  EXPECT_EQ(eighths(filled({0, 4, 8}, true)), (std::vector<int>{0, 4, 4, 8, 8, -1 - 4, -1 - 4, 0}));
  EXPECT_EQ(eighths(filled({0, 2, 4, 6, 8}, true)), (std::vector<int>{0, 2, 4, 6, 8, -1 - 6, -1 - 4, -1 - 2}));
  // Nine of sixteen give them all.
  EXPECT_EQ(filled({0, 1, 2, 3, 4, 5, 6, 7, 8}, true),
      (std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8, -1 - 7, -1 - 6, -1 - 5, -1 - 4, -1 - 3, -1 - 2, -1 - 1}));
}

TEST(DirectionSet, OnlyInBetweenMembersNeedSixteenths) {
  EXPECT_EQ(genie::directions_shown(1u << 0 | 1u << 4), 8);
  EXPECT_EQ(genie::directions_shown(0x5555), 8);
  EXPECT_EQ(genie::directions_shown(1u << 0 | 1u << 3), 16);
  EXPECT_EQ(genie::directions_shown(0xFFFF), 16);
}
