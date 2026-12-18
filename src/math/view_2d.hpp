// MIT License © 2026 Binary Dice Games
/**
 * @file view_2d.hpp
 * @brief genie::view_2d -- how one 2D coordinate space maps onto one
 *        viewport (spec/25_camera_parallax/DESIGN.md section 3.2).
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"

#include <algorithm>

namespace bdg::genie {

/// @brief Which way a view looks, in quarter turns (spec/53_view_directions/
///        DESIGN.md section 2). `north` puts world -y up on screen, `east`
///        world +x, `south` world +y and `west` world -x.
enum class view_heading : unsigned char { north, east, south, west };

/// @brief "North", "East", "South" or "West".
constexpr const char* view_heading_name(view_heading h) {
  constexpr const char* kNames[] = {"North", "East", "South", "West"};
  return kNames[static_cast<unsigned char>(h)];
}

/// @brief @p h turned by @p quarters quarter turns to the right (negative:
///        to the left).
constexpr view_heading turned_heading(view_heading h, int quarters) {
  return static_cast<view_heading>(((static_cast<int>(h) + quarters) % 4 + 4) % 4);
}

/**
 * @brief A camera view of one coordinate space: the only implementation of
 *        genie's world <-> screen projection.
 *
 * `screen = (turn(world) - camera) * zoom + size / 2 + origin`, where
 * `turn()` rotates the world about the camera by `heading`. "View space" is
 * the turned world: its +x is screen right and its +y screen down. World and
 * screen are both Y-down. A viewport's *base* view is built from its camera; each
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
  view_heading heading = view_heading::north;

  /// @brief Whether the view neither turns nor tilts, so a world rectangle is
  ///        a screen rectangle of the same orientation.
  bool is_identity() const { return perspective == 0.0f && heading == view_heading::north; }

  /// @brief A world direction (or offset) as a view-space one.
  vec2 turn_vector(vec2 d) const {
    switch (heading) {
    case view_heading::east:
      return {d.y, -d.x};
    case view_heading::south:
      return {-d.x, -d.y};
    case view_heading::west:
      return {-d.y, d.x};
    default:
      return d;
    }
  }

  /// @brief Inverse of `turn_vector()`.
  vec2 unturn_vector(vec2 d) const {
    switch (heading) {
    case view_heading::east:
      return {-d.y, d.x};
    case view_heading::south:
      return {-d.x, -d.y};
    case view_heading::west:
      return {d.y, -d.x};
    default:
      return d;
    }
  }

  /// @brief The world point @p p in view space (turned about `camera`).
  vec2 turn(vec2 p) const {
    if (heading == view_heading::north)
      return p;
    return camera + turn_vector(p - camera);
  }

  /// @brief Inverse of `turn()`.
  vec2 unturn(vec2 q) const {
    if (heading == view_heading::north)
      return q;
    return camera + unturn_vector(q - camera);
  }

  /// @brief The same camera facing north: the view that draws view-space
  ///        coordinates (`turn()`, `view_transform()`).
  view_2d facing_north() const {
    view_2d v = *this;
    v.heading = view_heading::north;
    return v;
  }

  /// @brief The bounding box of world rect @p r in view space.
  rect turn_rect(const rect& r) const {
    if (heading == view_heading::north)
      return r;
    const vec2 a = turn(r.min), b = turn(r.max);
    return {{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
  }

  /// @brief An object's world transform as its view-space one, so that code
  ///        written for a north view (`facing_north()`) draws and picks it.
  ///        A flat object turns with the ground; an @p upright one only moves,
  ///        keeping its shape, so that the point @p local_floor it stands on
  ///        lands on that point turned (spec/53_view_directions 3.1).
  transform2d view_transform(const transform2d& world, bool upright, vec2 local_floor = {}) const {
    if (heading == view_heading::north)
      return world;
    if (upright) {
      const vec2 base = world.apply(local_floor);
      const vec2 moved = turn(base) - base;
      transform2d out = world;
      out.tx += moved.x;
      out.ty += moved.y;
      return out;
    }
    const vec2 x = turn_vector({1.0f, 0.0f}), y = turn_vector({0.0f, 1.0f});
    const vec2 t = turn({0.0f, 0.0f});
    return transform2d::compose(transform2d{x.x, y.x, x.y, y.y, t.x, t.y}, world);
  }

  /// Smallest depth factor `depth()` returns: points at or past the horizon
  /// clamp here instead of dividing by zero.
  static constexpr float kMinDepth = 0.02f;

  /// @brief Depth factor `w` of the ground row at view-space @p view_y: 1 at
  ///        the camera's row, below 1 nearer the camera (drawn bigger).
  float depth(float view_y) const {
    if (perspective == 0.0f || size.y <= 0.0f)
      return 1.0f;
    const float w = 1.0f - perspective * 2.0f * zoom / size.y * (view_y - camera.y);
    return w < kMinDepth ? kMinDepth : w;
  }

  /// @brief `depth()` of the row through the world ground point @p world.
  float depth_at(vec2 world) const { return depth(turn(world).y); }

  /// @brief Ground scale at view row @p view_y: pixels per world unit there,
  ///        as a multiple of `zoom` (`1 / depth()`).
  float scale_at(float view_y) const { return 1.0f / depth(view_y); }

  /// @brief Screen position (pixels) of the ground point @p world.
  vec2 to_screen(vec2 world) const {
    const vec2 q = turn(world);
    const float k = scale_at(q.y);
    return {(q.x - camera.x) * zoom * k + size.x * 0.5f + origin.x,
            (q.y - camera.y) * zoom * k + size.y * 0.5f + origin.y};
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
    return unturn({sx * w + camera.x, sy * w + camera.y});
  }

  /// @brief Clip-space (NDC) position of the ground point @p world, ignoring
  ///        `origin`: the viewport's top-left maps to `(-1, -1)`, its
  ///        bottom-right to `(1, 1)` (spec/07_rendering/DESIGN.md,
  ///        "Clip-space orientation"). Precondition: non-zero `size`.
  vec2 to_clip(vec2 world) const {
    const vec2 q = turn(world);
    const float k = scale_at(q.y);
    float sx = (q.x - camera.x) * zoom * k + size.x * 0.5f;
    float sy = (q.y - camera.y) * zoom * k + size.y * 0.5f;
    return {sx / size.x * 2.0f - 1.0f, sy / size.y * 2.0f - 1.0f};
  }

  /// @brief Screen position of @p point on an upright object standing at the
  ///        ground point @p base: the offset from the base, scaled by the
  ///        ground scale at the base (spec/49 section 2). Only @p base turns
  ///        with the view; `point - base` is in view space (screen right,
  ///        height), so billboards keep facing the viewer. Equals
  ///        `to_screen(point)` when `is_identity()`.
  vec2 to_screen_upright(vec2 base, vec2 point) const {
    const vec2 b = to_screen(base);
    const float z = base.y - point.y; // height above the floor
    const vec2 q = turn(base);
    const float x = heading == view_heading::north ? point.x : q.x + (point.x - base.x);
    const float k = zoom * scale_at(q.y);
    // Height brings a point nearer the camera, so it is drawn larger about
    // the screen's centre column: tops lean away from the middle (verticals
    // converge below the view, like a camera looking down). x uses the depth
    // of the point itself; the vertical extent stays in world units.
    const float w = depth_after_rise(q.y, z);
    return {size.x * 0.5f + origin.x + (x - camera.x) * zoom / w, b.y - z * k};
  }

  /// @brief Inverse of `to_screen_upright()`: the point of an upright object
  ///        standing at the ground point @p base that is drawn at @p screen.
  ///        Used for exact picking of billboards.
  vec2 to_world_upright(vec2 base, vec2 screen) const {
    const vec2 b = to_screen(base);
    const vec2 q = turn(base);
    const float k = zoom * scale_at(q.y);
    const float z = (b.y - screen.y) / k;
    const float w = depth_after_rise(q.y, z);
    const float x = camera.x + (screen.x - size.x * 0.5f - origin.x) * w / zoom;
    return {heading == view_heading::north ? x : base.x + (x - q.x), base.y - z};
  }

  /// @brief Depth factor of a point @p z world units above the view-space
  ///        ground row @p base_y: rising is as good as moving that many units toward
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

  /// @brief The world rect the viewport covers (for culling). With
  ///        perspective: the bounding box of the visible ground, padded by
  ///        `perspective` times the half view size so that upright objects,
  ///        drawn larger than their world size near the camera, are not culled
  ///        while partly on screen.
  rect visible_rect() const {
    float half_w = (size.x * 0.5f) / zoom;
    float half_h = (size.y * 0.5f) / zoom;
    if (perspective == 0.0f) {
      const bool sideways = heading == view_heading::east || heading == view_heading::west;
      const float x = sideways ? half_h : half_w, y = sideways ? half_w : half_h;
      return rect{{camera.x - x, camera.y - y}, {camera.x + x, camera.y + y}};
    }
    const float s = perspective;
    const float pad_x = s * half_w;
    const float pad_y = s * half_h;
    const float far_w = half_w / (1.0f - s);
    // The view-space box relative to the camera, turned back to the world.
    const vec2 a = unturn_vector({-far_w - pad_x, -half_h / (1.0f - s) - pad_y});
    const vec2 b = unturn_vector({far_w + pad_x, half_h / (1.0f + s) + pad_y});
    return rect{{camera.x + std::min(a.x, b.x), camera.y + std::min(a.y, b.y)},
        {camera.x + std::max(a.x, b.x), camera.y + std::max(a.y, b.y)}};
  }

  /// @brief This view with `zoom * s`: a layer at distance `1 / s`.
  view_2d for_scale(float s) const {
    view_2d v = *this;
    v.zoom = zoom * s;
    return v;
  }

  /// @brief This view with the camera at the origin: a layer that does not
  ///        move with the camera but keeps its zoom. It is neither tilted nor
  ///        turned: screen-space layers (the HUD) ignore both.
  view_2d fixed_to_camera() const {
    view_2d v = *this;
    v.camera = vec2{};
    v.perspective = 0.0f;
    v.heading = view_heading::north;
    return v;
  }
};

} // namespace bdg::genie
