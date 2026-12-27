// MIT License © 2026 Binary Dice Games
/**
 * @file cull_volume_gizmo.hpp
 * @brief The geometry behind the Scene view's cull volume gizmo
 *        (spec/67_cull_volumes/DESIGN.md section 5): where the edges and the
 *        face handles of the box are drawn, and what dragging a face does.
 *        No ImGui; the drawing and the mouse handling are in
 *        `scene_gizmos.cpp`.
 */
#pragma once

#include "src/math/view_2d.hpp"
#include "src/scene/cull_volume_component.hpp"

#include <array>
#include <optional>
#include <utility>

namespace bdg::genie {

/// @brief A face of the box, by the bound that dragging it moves.
enum class box_face { none, min_x, max_x, min_y, max_y, min_z, max_z };

inline constexpr std::array<box_face, 6> kBoxFaces = {
    box_face::max_z, box_face::min_z, box_face::min_x, box_face::max_x, box_face::min_y, box_face::max_y};

/// @brief Where world point @p p, `p.z` above the ground, is drawn.
/// @param view  A layer's view (`layer_view()`).
vec2 box_point_on_screen(const view_2d& view, const vec3& p);

/// @brief The box's twelve edges on screen.
std::array<std::pair<vec2, vec2>, 12> box_edges_on_screen(const view_2d& view, const cull_box& box);

/// @brief The middle of @p face, where its handle sits.
vec3 box_face_centre(const cull_box& box, box_face face);

/// @brief How far on screen @p face moves per world unit that its bound
///        grows, or nothing when the view looks along that axis: the face then
///        has no handle.
std::optional<vec2> box_face_travel(const view_2d& view, const cull_box& box, box_face face);

/// @brief The world units a drag by @p mouse_delta (pixels) moves a face whose
///        `box_face_travel()` is @p travel.
float box_drag_amount(vec2 travel, vec2 mouse_delta);

/**
 * @brief @p start with the bound of @p face moved by @p amount. The opposite
 *        face stays, and the box keeps an extent of at least one unit (one
 *        step when snapping).
 * @param cell  Above 0: the bound snaps to multiples of it, a height to those
 *              of a quarter of it, so that it can fall between a floor and the
 *              walls standing on it.
 */
cull_box drag_box_face(const cull_box& start, box_face face, float amount, float cell = 0.0f);

} // namespace bdg::genie
