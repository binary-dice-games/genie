// MIT License © 2026 Binary Dice Games
/**
 * @file facing.hpp
 * @brief genie::facing -- the sixteen directions an object looks in, and the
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
///        go round in sixteenths of a turn, so relative ones add up.
enum class facing : unsigned char {
  south,
  south_south_east,
  south_east,
  east_south_east,
  east,
  east_north_east,
  north_east,
  north_north_east,
  north,
  north_north_west,
  north_west,
  west_north_west,
  west,
  west_south_west,
  south_west,
  south_south_west
};

/// @brief Directions a picture can show, a sixteenth of a turn apart: slot 0
///        is down on the screen, 4 right, 8 up and 12 left
///        (`kDirectionNames`).
inline constexpr int kDirectionSlots = 16;

/// @brief @p f turned by @p by, both relative to the same direction.
constexpr facing operator+(facing f, facing by) {
  return static_cast<facing>((static_cast<int>(f) + static_cast<int>(by)) & (kDirectionSlots - 1));
}

/// @brief The world direction of @p f. The longer of its components is 1, so
///        it is not unit length for all.
constexpr vec2 facing_vector(facing f) {
  constexpr float kT = 0.414213562373095f; // tan(22.5 degrees)
  constexpr float kX[] = {0, kT, 1, 1, 1, 1, 1, kT, 0, -kT, -1, -1, -1, -1, -1, -kT};
  constexpr float kY[] = {1, 1, 1, kT, 0, -kT, -1, -1, -1, -1, -1, -kT, 0, kT, 1, 1};
  return {kX[static_cast<int>(f)], kY[static_cast<int>(f)]};
}

/// @brief The facing nearest to the direction @p v; @p otherwise for a zero
///        (or not finite) vector.
/// @param directions  How many there are to choose from: 4, 8 or 16.
inline facing nearest_facing(vec2 v, facing otherwise, int directions = 8) {
  const float length_squared = v.x * v.x + v.y * v.y;
  if (!(length_squared > 0.0f) || !std::isfinite(length_squared))
    return otherwise;
  const float step = 6.28318530717959f / static_cast<float>(directions);
  const long nearest = std::lround(std::atan2(v.x, v.y) / step) * (kDirectionSlots / directions);
  return static_cast<facing>(nearest & (kDirectionSlots - 1));
}

/// @brief What a view of heading @p h adds to a facing to get its slot. 0 for
///        `north`, and for what no view turns: the simulation, flat sprites
///        and screen-space layers.
constexpr int view_turn(view_heading h) {
  return kDirectionSlots / 4 * static_cast<int>(quarter_heading(h)) - (is_diagonal(h) ? kDirectionSlots / 8 : 0);
}

/// @brief The slot showing an object that looks to @p world_facing in a view
///        of turn @p turn.
/// @param mirrored  The sprite is drawn mirrored left to right (a negative
///        world x scale), so its image must face the other way.
constexpr int direction_slot(facing world_facing, int turn, bool mirrored = false) {
  return (static_cast<int>(world_facing) + (mirrored ? -turn : turn)) & (kDirectionSlots - 1);
}

} // namespace bdg::genie
