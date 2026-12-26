// MIT License © 2026 Binary Dice Games
/// @file test_light_selection.cpp
/// @brief select_lights() (spec/66 LGT-1).
#include "src/imgui/light_selection.hpp"

#include <gtest/gtest.h>

using bdg::genie::light_rank;
using bdg::genie::select_lights;

TEST(LightSelectionTest, DirectionalThenScoreThenIdInTheOriginalOrder) {
  const std::vector<light_rank> lights{{false, 1.0f, 1}, {false, 5.0f, 2}, {true, 0.0f, 3}, {false, 5.0f, 4}};
  EXPECT_EQ(select_lights(lights, 8), (std::vector<size_t>{0, 1, 2, 3}));
  EXPECT_EQ(select_lights(lights, 2), (std::vector<size_t>{1, 2}));
}

TEST(LightSelectionTest, ALightUsedLastFrameIsNotSwappedForANearlyEqualOne) {
  std::vector<light_rank> lights{{false, 1.0f, 1, true}, {false, 1.05f, 2, false}};
  EXPECT_EQ(select_lights(lights, 1), (std::vector<size_t>{0}));
  lights[1].score = 1.2f;
  EXPECT_EQ(select_lights(lights, 1), (std::vector<size_t>{1}));
}
