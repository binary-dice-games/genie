// MIT License © 2026 Binary Dice Games
/**
 * @file view_2d.hpp
 * @brief genie::view_2d -- how one 2D coordinate space maps onto one
 *        viewport (spec/24_camera_parallax/DESIGN.md section 3.2).
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

namespace bdg::genie {

/**
 * @brief A camera view of one coordinate space: the only implementation of
 *        genie's world <-> screen projection.
 *
 * `screen = (world - camera) * zoom + size / 2 + origin`. World and screen
 * are both Y-down. A viewport's *base* view is built from its camera; each
 * layer's view is derived from it with `for_scale()` (parallax, scale
 * `1 / camera_distance`) or `fixed_to_camera()` (screen-space layers) --
 * see `layer_view()` in `src/scene/layer.hpp`.
 */
struct view_2d {
  vec2 camera{};      ///< Camera centre, in this space's coordinates.
  float zoom = 1.0f;  ///< Pixels per unit of this space.
  vec2 size{};        ///< Viewport size in pixels.
  vec2 origin{};      ///< Screen position of the viewport's top-left.

  /// @brief Screen position (pixels) of @p world.
  vec2 to_screen(vec2 world) const {
    return {(world.x - camera.x) * zoom + size.x * 0.5f + origin.x,
            (world.y - camera.y) * zoom + size.y * 0.5f + origin.y};
  }

  /// @brief Inverse of `to_screen()`. Precondition: `zoom != 0`.
  vec2 to_world(vec2 screen) const {
    return {(screen.x - origin.x - size.x * 0.5f) / zoom + camera.x,
            (screen.y - origin.y - size.y * 0.5f) / zoom + camera.y};
  }

  /// @brief Clip-space (NDC) position of @p world, ignoring `origin`:
  ///        the viewport's top-left maps to `(-1, -1)`, its bottom-right to
  ///        `(1, 1)` (spec/07_rendering/DESIGN.md, "Clip-space
  ///        orientation"). Precondition: non-zero `size`.
  vec2 to_clip(vec2 world) const {
    float sx = (world.x - camera.x) * zoom + size.x * 0.5f;
    float sy = (world.y - camera.y) * zoom + size.y * 0.5f;
    return {sx / size.x * 2.0f - 1.0f, sy / size.y * 2.0f - 1.0f};
  }

  /// @brief The rect of this space the viewport covers (for culling).
  rect visible_rect() const {
    float half_w = (size.x * 0.5f) / zoom;
    float half_h = (size.y * 0.5f) / zoom;
    return rect{{camera.x - half_w, camera.y - half_h},
                {camera.x + half_w, camera.y + half_h}};
  }

  /// @brief This view with `zoom * s`: a layer at distance `1 / s`.
  view_2d for_scale(float s) const {
    view_2d v = *this;
    v.zoom = zoom * s;
    return v;
  }

  /// @brief This view with the camera at the origin: a layer that does not
  ///        move with the camera but keeps its zoom.
  view_2d fixed_to_camera() const {
    view_2d v = *this;
    v.camera = vec2{};
    return v;
  }
};

} // namespace bdg::genie
