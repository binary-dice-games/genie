// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_plane.hpp
 * @brief genie::sketch_plane -- the sheet a sketch is drawn on: the ground, or
 *        a vertical sheet facing a side view (spec/32_sketch_layer/DESIGN.md
 *        section 3.1a).
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/math/vec3.hpp"
#include "src/math/view_2d.hpp"

#include <cmath>
#include <optional>

namespace bdg::genie {

/// @brief The view a sketch is drawn for. `ground` is what the top and
///        isometric views look at; the others are the side views' headings.
enum class sketch_view : unsigned char { ground, north, east, south, west };

/// @brief "Ground", "North", "East", "South" or "West".
constexpr const char* sketch_view_name(sketch_view v) {
  constexpr const char* kNames[] = {"Ground", "North", "East", "South", "West"};
  return kNames[static_cast<unsigned char>(v)];
}

/// @brief The sketch view a Scene view of @p pitch looking @p heading draws on.
constexpr sketch_view sketch_view_for(view_pitch pitch, view_heading heading) {
  return pitch == view_pitch::side
      ? static_cast<sketch_view>(1 + static_cast<unsigned char>(quarter_heading(heading)))
      : sketch_view::ground;
}

/**
 * @brief Places a sketch's 2D points in the world and in a view.
 *
 * A ground sketch's points are world (x, y). A standing sketch's are
 * (distance to the right as its view sees it, minus the height), so that
 * drawings are y-down in both; the sheet stands @p depth world units towards
 * the viewer from the world origin.
 */
struct sketch_plane {
  sketch_view view = sketch_view::ground;
  float depth = 0.0f; ///< Standing sketches only.

  bool standing() const { return view != sketch_view::ground; }

  /// @brief The world point (x, y, height) of the sketch point @p p.
  vec3 to_world(vec2 p) const {
    if (!standing())
      return {p.x, p.y, 0.0f};
    const vec2 g = turned().unturn({p.x, depth});
    return {g.x, g.y, -p.y};
  }

  /// @brief The sketch point nearest to @p world: its distance to the sheet is
  ///        dropped.
  vec2 project(const vec3& world) const {
    if (!standing())
      return {world.x, world.y};
    return {turned().turn({world.x, world.y}).x, -world.z};
  }

  /// @brief Screen position of the sketch point @p p in the Scene view @p v.
  vec2 to_screen(const view_2d& v, vec2 p) const {
    if (!standing())
      return v.to_screen(p);
    const vec3 w = to_world(p);
    return v.to_screen_upright({w.x, w.y}, {w.x, w.y - w.z});
  }

  /// @brief Whether @p v sees the sheet edge on, so that it neither shows nor
  ///        can be drawn on.
  bool edge_on(const view_2d& v) const {
    const vec2 at = near_camera(v);
    const vec2 o = to_screen(v, at);
    const vec2 x = to_screen(v, {at.x + 1.0f, at.y}) - o, y = to_screen(v, {at.x, at.y + 1.0f}) - o;
    return std::abs(x.x * y.y - x.y * y.x) < 0.05f * v.zoom * v.zoom;
  }

  /// @brief The sketch point drawn at @p screen, or empty when the view sees
  ///        the sheet edge on or @p screen lies past its horizon.
  std::optional<vec2> from_screen(const view_2d& v, vec2 screen) const {
    if (v.zoom == 0.0f || edge_on(v))
      return std::nullopt;
    if (!standing() && v.pitch != view_pitch::side)
      return v.point_on_floor(screen, 0.0f);
    // Newton's method: exact at once without perspective, where the mapping is
    // affine, and a few steps with it.
    vec2 p = near_camera(v);
    const float h = 1.0f / v.zoom;
    for (int i = 0; i < 12; ++i) {
      const vec2 at = to_screen(v, p);
      const vec2 miss = screen - at;
      if (miss.length() < 0.01f)
        return p;
      const vec2 x = to_screen(v, {p.x + h, p.y}) - at, y = to_screen(v, {p.x, p.y + h}) - at;
      const float det = x.x * y.y - x.y * y.x;
      if (std::abs(det) < 1e-4f)
        return std::nullopt;
      p.x += (miss.x * y.y - miss.y * y.x) / det * h;
      p.y += (x.x * miss.y - x.y * miss.x) / det * h;
    }
    if ((screen - to_screen(v, p)).length() < 0.5f)
      return p;
    return std::nullopt;
  }

 private:
  /// @brief A view at the world origin with the sketch's heading.
  view_2d turned() const {
    view_2d v;
    v.heading = static_cast<view_heading>(static_cast<unsigned char>(view) - 1);
    return v;
  }
  /// @brief The sketch point at the middle of the view (`lift` is minus the
  ///        camera's height).
  vec2 near_camera(const view_2d& v) const { return project({v.camera.x, v.camera.y, -v.lift}); }
};

} // namespace bdg::genie
