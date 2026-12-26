// MIT License © 2026 Binary Dice Games
/**
 * @file direction_set.hpp
 * @brief Names and slots of direction sets: images, animations or tile pages
 *        that show one thing from several sides
 *        (spec/64_directional_sprites/DESIGN.md sections 2.2, 2.3).
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace bdg::genie {

/// @brief The direction each slot shows on the screen, as names end in it
///        (`tree-down`, `walk-up-left`).
inline constexpr std::array<std::string_view, 8> kDirectionNames{
    "down", "down-right", "right", "up-right", "up", "up-left", "left", "down-left"};

/// @brief Splits a member name into its set's name and its slot. The longest
///        direction counts: `go-up-left` is `go` facing `up-left`.
/// @return `std::nullopt` if @p name does not end in `-<direction>` or
///         nothing is left before it.
constexpr std::optional<std::pair<std::string_view, int>> split_direction(std::string_view name) {
  std::optional<std::pair<std::string_view, int>> best;
  for (int slot = 0; slot < 8; ++slot) {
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
 * @brief Fills the eight slots of a set from the members it has, so that
 *        drawing never meets a missing direction.
 *
 * With @p mirror a missing direction first takes its left-right opposite,
 * mirrored. The others take the nearest direction found so far: an odd slot
 * tries +1, -1, +2, -2, ... and an even one -1, +1, -2, +2, ... which undoes
 * the eighth of a turn between a top and an isometric view.
 * @param members  Bit `s` is set when the set has a member of slot `s`.
 */
constexpr std::array<direction_source, 8> fill_direction_slots(uint8_t members, bool mirror) {
  const auto has = [&](int slot) { return (members >> (slot & 7) & 1) != 0; };
  std::array<direction_source, 8> own{};
  for (int slot = 0; slot < 8; ++slot) {
    if (has(slot))
      own[static_cast<size_t>(slot)] = {slot, false};
    else if (mirror && has(8 - slot))
      own[static_cast<size_t>(slot)] = {(8 - slot) & 7, true};
  }
  std::array<direction_source, 8> out = own;
  for (int slot = 0; slot < 8; ++slot) {
    direction_source& s = out[static_cast<size_t>(slot)];
    const int first = slot % 2 ? 1 : -1;
    for (int distance = 1; distance <= 4 && s.slot < 0; ++distance)
      for (const int step : {first * distance, -first * distance})
        if (s.slot < 0)
          s = own[static_cast<size_t>((slot + step) & 7)];
  }
  return out;
}

} // namespace bdg::genie
