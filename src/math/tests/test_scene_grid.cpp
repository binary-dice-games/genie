// MIT License © 2026 Binary Dice Games
//
// Snapping to the scene grid and the slice cut of the Scene views
// (spec/21_editor_ux/DESIGN.md section 4.2).
#include <gtest/gtest.h>

#include "src/math/scene_grid.hpp"
#include "src/math/slice_cut.hpp"

using bdg::genie::slice_cut;
using bdg::genie::snap_center_or_corner;
using bdg::genie::snap_half_cell;
using bdg::genie::vec2;

TEST(SceneGrid, SnapsOneAxisToHalfCells) {
  EXPECT_FLOAT_EQ(snap_half_cell(7.0f, 32.0f), 0.0f);
  EXPECT_FLOAT_EQ(snap_half_cell(9.0f, 32.0f), 16.0f);
  EXPECT_FLOAT_EQ(snap_half_cell(-41.0f, 32.0f), -48.0f);
  EXPECT_FLOAT_EQ(snap_half_cell(7.0f, 0.0f), 7.0f);
}

TEST(SceneGrid, SnapsToTheNearestCellCentreOrCorner) {
  auto snapped = [](float x, float y) {
    snap_center_or_corner(x, y, 32.0f);
    return std::pair{x, y};
  };
  EXPECT_EQ(snapped(3.0f, -4.0f), (std::pair{0.0f, 0.0f}));
  EXPECT_EQ(snapped(14.0f, 19.0f), (std::pair{16.0f, 16.0f}));
  EXPECT_EQ(snapped(-19.0f, 45.0f), (std::pair{-16.0f, 48.0f}));
  // An edge's middle is neither: the nearer of the corner and the centre.
  EXPECT_EQ(snapped(16.0f, 3.0f), (std::pair{16.0f, 16.0f}));
}

TEST(SliceCut, ContainsWhatLiesInEveryBand) {
  slice_cut cut;
  EXPECT_TRUE(cut.contains(1e6f, -1e6f, 0.0f)) << "nothing is sliced";
  cut.z = vec2{32.0f, 96.0f}; // levels 1 and 2
  EXPECT_FALSE(cut.contains(0.0f, 0.0f, 0.0f));
  EXPECT_TRUE(cut.contains(0.0f, 0.0f, 32.0f));
  EXPECT_TRUE(cut.contains(0.0f, 0.0f, 95.0f));
  EXPECT_FALSE(cut.contains(0.0f, 0.0f, 96.0f));
  cut.x = vec2{0.0f, 32.0f};
  EXPECT_FALSE(cut.contains(40.0f, 0.0f, 40.0f));
  EXPECT_FALSE(cut.hides());
  cut.alpha = 0.0f;
  EXPECT_TRUE(cut.hides());
}
