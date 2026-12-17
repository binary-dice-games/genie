// MIT License © 2026 Binary Dice Games
/**
 * @file view_2d.hpp
 * @brief genie::view_2d -- how one 2D coordinate space maps onto one
 *        viewport (spec/25_camera_parallax/DESIGN.md section 3.2).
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
  /// Ground perspective strength `s` in `[0, 1)` (spec/49_fake_perspective/
  /// DESIGN.md section 2): the plane is tilted so the scale is `1 + s` at the
  /// screen's bottom edge and `1 - s` at its top edge. 0 is orthographic.
  float perspective = 0.0f;
  /// How much upright objects lean with height, in `[0, 1]`: 1 is a camera
  /// looking down (verticals converge below the view, tops lean away from the
  /// middle), 0 keeps verticals parallel to the screen's y axis. Only used
  /// with `perspective`.
  float lean = 1.0f;

  /// Smallest depth factor `depth()` returns: points at or past the horizon
  /// clamp here instead of dividing by zero.
  static constexpr float kMinDepth = 0.02f;

  /// @brief Depth factor `w` of the ground row at world @p world_y: 1 at the
  ///        camera's row, below 1 nearer the camera (drawn bigger).
  float depth(float world_y) const {
    if (perspective == 0.0f || size.y <= 0.0f)
      return 1.0f;
    const float w = 1.0f - perspective * 2.0f * zoom / size.y * (world_y - camera.y);
    return w < kMinDepth ? kMinDepth : w;
  }

  /// @brief Ground scale at world row @p world_y: pixels per world unit
  ///        there, as a multiple of `zoom` (`1 / depth()`).
  float scale_at(float world_y) const { return 1.0f / depth(world_y); }

  /// @brief Screen position (pixels) of the ground point @p world.
  vec2 to_screen(vec2 world) const {
    const float k = scale_at(world.y);
    return {(world.x - camera.x) * zoom * k + size.x * 0.5f + origin.x,
            (world.y - camera.y) * zoom * k + size.y * 0.5f + origin.y};
  }

  /// @brief Inverse of `to_screen()`. Precondition: `zoom != 0`. A screen
  ///        point at or above the horizon maps to the far clamp.
  vec2 to_world(vec2 screen) const {
    const float sx = (screen.x - origin.x - size.x * 0.5f) / zoom;
    const float sy = (screen.y - origin.y - size.y * 0.5f) / zoom;
    float w = 1.0f;
    if (perspective != 0.0f && size.y > 0.0f) {
      const float d = 1.0f + perspective * 2.0f / size.y * zoom * sy;
      w = 1.0f / (d < kMinDepth ? kMinDepth : d);
    }
    return {sx * w + camera.x, sy * w + camera.y};
  }

  /// @brief Clip-space (NDC) position of the ground point @p world, ignoring
  ///        `origin`: the viewport's top-left maps to `(-1, -1)`, its
  ///        bottom-right to `(1, 1)` (spec/07_rendering/DESIGN.md,
  ///        "Clip-space orientation"). Precondition: non-zero `size`.
  vec2 to_clip(vec2 world) const {
    const float k = scale_at(world.y);
    float sx = (world.x - camera.x) * zoom * k + size.x * 0.5f;
    float sy = (world.y - camera.y) * zoom * k + size.y * 0.5f;
    return {sx / size.x * 2.0f - 1.0f, sy / size.y * 2.0f - 1.0f};
  }

  /// @brief Screen position of @p point on an upright object standing at the
  ///        ground point @p base: the offset from the base, scaled by the
  ///        ground scale at the base (spec/49 section 2). Equals
  ///        `to_screen(point)` without perspective.
  vec2 to_screen_upright(vec2 base, vec2 point) const {
    const vec2 b = to_screen(base);
    const float z = base.y - point.y; // height above the floor
    const float k = zoom * scale_at(base.y);
    // Height brings a point nearer the camera, so it is drawn larger about
    // the screen's centre column: tops lean away from the middle (verticals
    // converge below the view, like a camera looking down). x uses the depth
    // of the point itself; the vertical extent stays in world units.
    const float w = depth_after_rise(base.y, z);
    return {size.x * 0.5f + origin.x + (point.x - camera.x) * zoom / w, b.y - z * k};
  }

  /// @brief Inverse of `to_screen_upright()`: the point of an upright object
  ///        standing at the ground point @p base that is drawn at @p screen.
  ///        Used for exact picking of billboards.
  vec2 to_world_upright(vec2 base, vec2 screen) const {
    const vec2 b = to_screen(base);
    const float k = zoom * scale_at(base.y);
    const float z = (b.y - screen.y) / k;
    const float w = depth_after_rise(base.y, z);
    return {camera.x + (screen.x - size.x * 0.5f - origin.x) * w / zoom, base.y - z};
  }

  /// @brief Depth factor of a point @p z world units above the ground row
  ///        @p base_y: rising is as good as moving that many units toward
  ///        the camera (a 45-degree look; spec/49 section 2).
  float depth_after_rise(float base_y, float z) const {
    if (perspective == 0.0f || size.y <= 0.0f)
      return 1.0f;
    const float w = depth(base_y) - lean * perspective * 2.0f * zoom / size.y * z;
    return w < kMinDepth ? kMinDepth : w;
  }

  /// @brief `to_clip()` for an upright object's @p point (see
  ///        `to_screen_upright()`).
  vec2 to_clip_upright(vec2 base, vec2 point) const {
    const vec2 s = to_screen_upright(base, point) - origin;
    return {s.x / size.x * 2.0f - 1.0f, s.y / size.y * 2.0f - 1.0f};
  }

  /// @brief The rect of this space the viewport covers (for culling). With
  ///        perspective: the bounding box of the visible ground, padded by
  ///        `perspective` times the half view size so that upright objects,
  ///        drawn larger than their world size near the camera, are not culled
  ///        while partly on screen.
  rect visible_rect() const {
    float half_w = (size.x * 0.5f) / zoom;
    float half_h = (size.y * 0.5f) / zoom;
    if (perspective == 0.0f)
      return rect{{camera.x - half_w, camera.y - half_h}, {camera.x + half_w, camera.y + half_h}};
    const float s = perspective;
    const float pad_x = s * half_w;
    const float pad_y = s * half_h;
    const float far_w = half_w / (1.0f - s);
    return rect{{camera.x - far_w - pad_x, camera.y - half_h / (1.0f - s) - pad_y},
        {camera.x + far_w + pad_x, camera.y + half_h / (1.0f + s) + pad_y}};
  }

  /// @brief This view with `zoom * s`: a layer at distance `1 / s`.
  view_2d for_scale(float s) const {
    view_2d v = *this;
    v.zoom = zoom * s;
    return v;
  }

  /// @brief This view with the camera at the origin: a layer that does not
  ///        move with the camera but keeps its zoom. It is not tilted:
  ///        screen-space layers (the HUD) ignore perspective.
  view_2d fixed_to_camera() const {
    view_2d v = *this;
    v.camera = vec2{};
    v.perspective = 0.0f;
    return v;
  }
};

} // namespace bdg::genie
