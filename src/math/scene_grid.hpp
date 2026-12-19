// MIT License © 2026 Binary Dice Games
/**
 * @file scene_grid.hpp
 * @brief The scene grid's slice and cell rules (spec/56_scene_grid/DESIGN.md
 *        sections 3.1 and 3.3), shared by every system that asks which level
 *        or depth row something is in.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bdg::genie {

/// @brief A cell of the scene grid: `x` column, `y` depth row, `z` level.
struct grid_cell {
  int32_t x = 0;
  int32_t y = 0;
  int32_t z = 0;

  friend bool operator==(const grid_cell&, const grid_cell&) = default;
};

/// @brief Tolerance, in cells, that keeps a coordinate lying exactly on a
///        cell boundary (an object standing on a floor) in the cell above it
///        despite float rounding.
inline constexpr double kGridSliceEpsilon = 1e-4;

/**
 * @brief The index of the grid cell holding @p coord along one axis:
 *        `floor(coord / cell + kGridSliceEpsilon)`, clamped to the int32
 *        range. A non-positive @p cell is treated as 32.
 */
inline int32_t grid_index(double coord, float cell) {
  const double c = cell > 0.0f ? static_cast<double>(cell) : 32.0;
  const double index = std::floor(coord / c + kGridSliceEpsilon);
  return static_cast<int32_t>(std::clamp(index, -1.0e9, 1.0e9));
}

} // namespace bdg::genie
