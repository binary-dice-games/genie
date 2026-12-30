// MIT License © 2026 Binary Dice Games
/**
 * @file direction_set.hpp
 * @brief Names and slots of direction sets: images, animations or tile pages
 *        that show one thing from several sides
 *        (spec/64_directional_sprites/DESIGN.md sections 2.2, 2.3).
 */
#pragma once

#include "src/math/facing.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace bdg::genie {

/// @brief The direction each slot shows on the screen, as names end in it
///        (`tree-down`, `walk-up-left`). Those between a straight and a
///        diagonal one name the straight one first: `down-by-right` lies
///        between `down` and `down-right`.
inline constexpr std::array<std::string_view, kDirectionSlots> kDirectionNames{"down", "down-by-right", "down-right",
    "right-by-down", "right", "right-by-up", "up-right", "up-by-right", "up", "up-by-left", "up-left", "left-by-up",
    "left", "left-by-down", "down-left", "down-by-left"};

/// @brief Splits a member name into its set's name and its slot. The longest
///        direction counts: `go-up-left` is `go` facing `up-left`.
/// @return `std::nullopt` if @p name does not end in `-<direction>` or
///         nothing is left before it.
constexpr std::optional<std::pair<std::string_view, int>> split_direction(std::string_view name) {
  std::optional<std::pair<std::string_view, int>> best;
  for (int slot = 0; slot < kDirectionSlots; ++slot) {
    const std::string_view direction = kDirectionNames[static_cast<size_t>(slot)];
    if (name.size() <= direction.size() + 1 || !name.ends_with(direction) ||
        name[name.size() - direction.size() - 1] != '-')
      continue;
    const std::string_view base = name.substr(0, name.size() - direction.size() - 1);
    if (!best || base.size() < best->first.size())
      best = {base, slot};
  }
  return best;
}

/// @brief What a slot of a set shows: a member, maybe mirrored left to right.
struct direction_source {
  int slot = -1; ///< The member's own slot; -1 for a set without members.
  bool mirrored = false;
};

/**
 * @brief Fills the slots of a set from the members it has, so that drawing
 *        never meets a missing direction. The members may be of 4, 8, 16 or
 *        any other choice of directions.
 *
 * With @p mirror a missing direction first takes its left-right opposite,
 * mirrored. The others take the nearest direction found so far. Of two equally
 * near, a straight direction (down, right, up, left) takes the one before it
 * and any other the one after it, which undoes the eighth of a turn between a
 * top and an isometric view.
 * @param members  Bit `s` is set when the set has a member of slot `s`.
 */
constexpr std::array<direction_source, kDirectionSlots> fill_direction_slots(uint16_t members, bool mirror) {
  constexpr int kMask = kDirectionSlots - 1;
  const auto has = [&](int slot) { return (members >> (slot & kMask) & 1) != 0; };
  std::array<direction_source, kDirectionSlots> own{};
  for (int slot = 0; slot < kDirectionSlots; ++slot) {
    if (has(slot))
      own[static_cast<size_t>(slot)] = {slot, false};
    else if (mirror && has(kDirectionSlots - slot))
      own[static_cast<size_t>(slot)] = {(kDirectionSlots - slot) & kMask, true};
  }
  std::array<direction_source, kDirectionSlots> out = own;
  for (int slot = 0; slot < kDirectionSlots; ++slot) {
    direction_source& s = out[static_cast<size_t>(slot)];
    const int first = slot % (kDirectionSlots / 4) ? 1 : -1;
    for (int distance = 1; distance <= kDirectionSlots / 2 && s.slot < 0; ++distance)
      for (const int step : {first * distance, -first * distance})
        if (s.slot < 0)
          s = own[static_cast<size_t>((slot + step) & kMask)];
  }
  return out;
}

/// @brief How finely an object should turn to show what the @p members of a
///        set (as in fill_direction_slots()) tell apart: 16 when one lies
///        between two eighths of a turn, else 8.
constexpr int directions_shown(uint16_t members) {
  return (members & 0xAAAAu) != 0 ? 16 : 8;
}

} // namespace bdg::genie
