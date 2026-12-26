// MIT License © 2026 Binary Dice Games
/**
 * @file facing.hpp
 * @brief genie::facing -- the eight directions an object looks in, and the
 *        picture of it a view shows (spec/64_directional_sprites/DESIGN.md
 *        section 2).
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/math/view_2d.hpp"

#include <cmath>
#include <cstdint>

namespace bdg::genie {

/// @brief Where an object looks. World +x is east and +y south; the numbers
///        go round in eighths of a turn, so relative ones add up.
enum class facing : unsigned char {
  south,
  south_east,
  east,
  north_east,
  north,
  north_west,
  west,
  south_west
};

/// @brief Directions a picture can show: slots 0-7 are down, down-right,
///        right, up-right, up, up-left, left and down-left on the screen.
inline constexpr int kDirectionSlots = 8;

/// @brief @p f turned by @p by, both relative to the same direction.
constexpr facing operator+(facing f, facing by) {
  return static_cast<facing>((static_cast<int>(f) + static_cast<int>(by)) & 7);
}

/// @brief The world direction of @p f, its components -1, 0 or 1 (not unit
///        length for a diagonal).
constexpr vec2 facing_vector(facing f) {
  constexpr float kX[] = {0, 1, 1, 1, 0, -1, -1, -1};
  constexpr float kY[] = {1, 1, 0, -1, -1, -1, 0, 1};
  return {kX[static_cast<int>(f)], kY[static_cast<int>(f)]};
}

/// @brief The facing nearest to the direction @p v; @p otherwise for a zero
///        (or not finite) vector.
inline facing nearest_facing(vec2 v, facing otherwise) {
  const float length_squared = v.x * v.x + v.y * v.y;
  if (!(length_squared > 0.0f) || !std::isfinite(length_squared))
    return otherwise;
  constexpr float kEighth = 0.785398163397448f;
  return static_cast<facing>(std::lround(std::atan2(v.x, v.y) / kEighth) & 7);
}

/// @brief What a view of heading @p h adds to a facing to get its slot. 0 for
///        `north`, and for what no view turns: the simulation, flat sprites
///        and screen-space layers.
constexpr int view_turn(view_heading h) {
  return 2 * static_cast<int>(quarter_heading(h)) - (is_diagonal(h) ? 1 : 0);
}

/// @brief The slot showing an object that looks to @p world_facing in a view
///        of turn @p turn.
/// @param mirrored  The sprite is drawn mirrored left to right (a negative
///        world x scale), so its image must face the other way.
constexpr int direction_slot(facing world_facing, int turn, bool mirrored = false) {
  return (static_cast<int>(world_facing) + (mirrored ? -turn : turn)) & 7;
}

} // namespace bdg::genie
