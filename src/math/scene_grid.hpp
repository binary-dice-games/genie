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

/// @brief @p coord rounded to the nearest half of @p cell: a cell boundary or
///        a cell centre along one axis. A non-positive @p cell changes nothing.
inline float snap_half_cell(float coord, float cell) {
  if (cell <= 0.0f)
    return coord;
  const float half = cell * 0.5f;
  return std::round(coord / half) * half;
}

/// @brief The tile centre or tile corner of a grid of @p cell sized squares
///        nearest to `(x, y)`, which is changed in place. Edge midpoints are
///        neither. A non-positive @p cell changes nothing.
inline void snap_center_or_corner(float& x, float& y, float cell) {
  if (cell <= 0.0f)
    return;
  const float corner_x = std::round(x / cell) * cell, corner_y = std::round(y / cell) * cell;
  const float centre_x = (std::floor(x / cell) + 0.5f) * cell, centre_y = (std::floor(y / cell) + 0.5f) * cell;
  const auto distance = [&](float px, float py) { return (px - x) * (px - x) + (py - y) * (py - y); };
  const bool corner = distance(corner_x, corner_y) <= distance(centre_x, centre_y);
  x = corner ? corner_x : centre_x;
  y = corner ? corner_y : centre_y;
}

} // namespace bdg::genie
