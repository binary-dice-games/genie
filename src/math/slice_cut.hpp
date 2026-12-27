// MIT License © 2026 Binary Dice Games
/**
 * @file slice_cut.hpp
 * @brief The part of the scene grid the Scene views slice to
 *        (spec/21_editor_ux/DESIGN.md section 4.2).
 */
#pragma once

#include "src/math/vec2.hpp"

#include <optional>

namespace bdg::genie {

/// @brief Bands of the sliced axes, in world units, and how what lies outside
///        them is drawn. An axis without a band is not sliced.
struct slice_cut {
  /// Keeps a coordinate lying exactly on a boundary in the band above it.
  static constexpr float kSlack = 0.01f;

  std::optional<vec2> x; ///< `{lo, hi}` of the columns shown.
  std::optional<vec2> y; ///< Depth rows.
  std::optional<vec2> z; ///< Levels (heights).
  float alpha = 0.3f;    ///< Opacity outside; 0 hides.
  float shade = 0.4f;    ///< Colour factor outside.
  bool top_floors = false; ///< Floors at `z->y` belong too (painting block tops).

  /// @brief Whether outside parts are not drawn (nor picked) at all.
  bool hides() const { return alpha <= 0.0f; }

  /// @brief Whether @p value lies in @p band (always, without one).
  static bool within(const std::optional<vec2>& band, float value) {
    return !band || (value > band->x - kSlack && value < band->y - kSlack);
  }

  /// @brief Whether the point `(px, py, pz)` is inside every band.
  bool contains(float px, float py, float pz) const { return within(x, px) && within(y, py) && within(z, pz); }
};

} // namespace bdg::genie
