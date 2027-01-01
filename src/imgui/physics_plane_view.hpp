// MIT License © 2026 Binary Dice Games
/**
 * @file physics_plane_view.hpp
 * @brief Where points of the physics plane are on the screen, for colliders
 *        and shape gizmos.
 */
#pragma once

#include "src/imgui/viewport_common.hpp"

namespace bdg::genie::viewport {

/// @brief Draws points of the physics plane where the simulation has them
///        (spec/55_side_view/DESIGN.md section 3.4), so every view shows the
///        same shapes: lying on the ground of a floor-plane scene, standing at
///        their depth in a vertical-plane one. A view along the plane sees it
///        edge on, as a line.
struct physics_plane_view {
  view_2d view;
  /// Points are (x, -height), else floor points.
  bool vertical = false;

  /// @param lyr  The collider's layer.
  physics_plane_view(const view_2d& base, const layer& lyr, bool vertical_physics) : view(layer_view(base, lyr)) {
    // A planar layer (HUD, backdrop) has no heights: it shows (x, y).
    vertical = vertical_physics && !planar();
  }

  bool planar() const { return view.level_height <= 0.0f; }

  /// @brief Screen position of plane point @p p; @p across is its coordinate
  ///        across the plane: the height, or in a vertical scene the depth.
  ImVec2 at(vec2 p, float across) const {
    if (planar())
      return to_im(view.to_screen(p));
    if (vertical)
      return to_im(view.to_screen_upright({p.x, across}, {p.x, across + p.y}));
    return to_im(view.to_screen_upright(p, {p.x, p.y - across}));
  }
};

} // namespace bdg::genie::viewport
