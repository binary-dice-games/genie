// MIT License © 2026 Binary Dice Games
/**
 * @file light_gizmo.hpp
 * @brief The geometry behind the Scene view's light gizmos: where the handles
 *        of a Point/spot light (outer and inner radius, outer and inner angle)
 *        and of a Directional light (aim and elevation) sit, and what dragging
 *        one of them does. World-space math only, so it is exact under the
 *        ground perspective and testable without ImGui; the drawing and the
 *        mouse handling are in `genie_ui_renderer.cpp`.
 *
 * Angles are degrees unless a name says radians; positive turns follow
 * `atan2(y, x)` (clockwise on the y-down screen), like the rotate gizmo.
 */
#pragma once

#include "src/math/vec2.hpp"

namespace bdg::genie {

/// @brief What a light gizmo handle edits: the first four are a Point light's,
///        `aim` and `elevation` a Directional light's.
enum class light_part { none, outer_radius, inner_radius, outer_angle, inner_angle, aim, elevation };

/// @brief A Point light as the gizmo sees it, in world units.
struct spot_shape {
  vec2 center{};            ///< The floor point the light stands on.
  vec2 forward{0.0f, -1.0f}; ///< Unit direction the cone points.
  float outer_radius = 200.0f;
  float inner_radius = 0.0f;
  float outer_angle = 360.0f; ///< Full cone opening; 360 is a round light.
  float inner_angle = 360.0f;
};

/// @brief Where @p part's handle sits. Radius handles sit on the forward axis,
///        angle handles on the cone's `+angle / 2` edge (the outer one at the
///        outer radius, the inner one halfway between the radii).
/// @param min_offset  Smallest distance from the center a handle may sit at
///        (so an inner radius of 0 still has a grabbable handle).
vec2 spot_handle_world(const spot_shape& shape, light_part part, float min_offset);

/**
 * @brief The shape after dragging @p part with the mouse from @p start_mouse
 *        to @p mouse (world positions). Radii move by the change of the
 *        mouse's distance from the center, angles follow the mouse's angle
 *        from the forward direction. The result keeps `inner <= outer` for
 *        both radius and angle (shrinking the outer one pulls the inner one
 *        with it) and angles in [0, 360].
 * @param snap  Round radii to 10 world units and angles to 5 degrees.
 */
spot_shape drag_spot_part(const spot_shape& start, light_part part, vec2 start_mouse, vec2 mouse, bool snap);

/// @brief A Directional light as the gizmo sees it.
struct sun_shape {
  vec2 origin{};
  vec2 forward{0.0f, -1.0f}; ///< Unit direction the light travels.
  float elevation = 0.0f;    ///< Degrees out of the scene plane, [0, 90].
};

/// @brief The aim handle: @p length along the travel direction.
vec2 sun_aim_world(const sun_shape& shape, float length);
/// @brief The elevation handle, on the arc of @p radius that sweeps from the
///        travel direction (elevation 0) a quarter turn to the `+` side (90).
vec2 sun_elevation_world(const sun_shape& shape, float radius);
/// @brief The elevation (degrees, [0, 90]) that puts the elevation handle
///        under @p mouse; @p snap rounds to 5 degrees.
float drag_sun_elevation(const sun_shape& shape, vec2 mouse, bool snap);
/// @brief The angle in radians the aim turns by when the mouse moves from
///        @p start_mouse to @p mouse around @p origin.
float sun_aim_turn(vec2 origin, vec2 start_mouse, vec2 mouse);

/// @brief The signed angle in radians from @p from to @p to (zero if either
///        is a zero vector).
float signed_angle(vec2 from, vec2 to);

} // namespace bdg::genie
