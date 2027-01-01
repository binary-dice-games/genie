// MIT License © 2026 Binary Dice Games
/**
 * @file shape_gizmo.hpp
 * @brief The geometry behind the Scene view's shape gizmo
 *        (spec/74_shapes/DESIGN.md section 5.1): the handles of a `shape2d`
 *        and the shape after dragging one. In the shape's own space and
 *        testable without ImGui; drawing and the mouse are in
 *        `shape_gizmos.cpp`.
 */
#pragma once

#include "src/math/shape2d.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace bdg::genie {

/// @brief What a handle moves.
enum class shape_part : uint8_t {
  none,
  edge, ///< A side or corner of a box.
  radius, ///< A circle's edge.
  centre, ///< The offset of a point, box or circle.
  point, ///< One of the points.
  section, ///< Between two points: adds one there.
};

/// @brief One handle.
struct shape_handle {
  shape_part part = shape_part::none;
  int index = -1; ///< `point`: which; `section`: the one it starts at.
  int side_x = 0; ///< `edge`: -1, 0 or 1 across, and along.
  int side_y = 0;
  vec2 on; ///< The place on the shape it moves.
  vec2 at; ///< Where it is drawn: away from the centre of a tiny shape.

  /// @brief Whether both are the same handle, wherever they are now.
  bool same(const shape_handle& other) const {
    return part == other.part && index == other.index && side_x == other.side_x && side_y == other.side_y;
  }
};

/**
 * @brief The handles of @p shape.
 * @param min_extent   Those of a box or circle stay at least this far from
 *        its centre (per axis), so that a tiny one can be grabbed.
 * @param fixed_start  The first point of an open outline has none.
 */
std::vector<shape_handle> shape_handles(const shape2d& shape, vec2 min_extent = {}, bool fixed_start = false);

/**
 * @brief @p start after dragging @p handle, one of its `shape_handles()`, to
 *        @p to (where `handle.on` goes).
 *
 * The opposite side of a box stays where it is, and it never turns inside
 * out.
 * @param about_centre  A box's centre stays instead.
 */
shape_params drag_shape(const shape_params& start, const shape_handle& handle, vec2 to, bool about_centre = false);

/// @brief @p params without point @p index, or nothing when the kind needs
///        every point it has.
std::optional<shape_params> without_point(const shape_params& params, int index);

/**
 * @brief The point near @p from that is drawn at @p screen.
 *
 * Works for any smooth projection. Where a direction does not show (a shape
 * seen edge on), the point does not move along it.
 * @param project  From a shape's space to the screen.
 */
vec2 point_drawn_at(const std::function<vec2(vec2)>& project, vec2 from, vec2 screen);

} // namespace bdg::genie
