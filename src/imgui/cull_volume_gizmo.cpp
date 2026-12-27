// MIT License © 2026 Binary Dice Games
/// @file cull_volume_gizmo.cpp
/// @brief Geometry of the cull volume gizmo.
#include "src/imgui/cull_volume_gizmo.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

namespace {

bool is_max(box_face face) {
  return face == box_face::max_x || face == box_face::max_y || face == box_face::max_z;
}

/// The bound @p face stands for, in @p box.
float& bound_of(cull_box& box, box_face face) {
  switch (face) {
  case box_face::min_x:
    return box.min.x;
  case box_face::max_x:
    return box.max.x;
  case box_face::min_y:
    return box.min.y;
  case box_face::max_y:
    return box.max.y;
  case box_face::min_z:
    return box.min.z;
  default:
    return box.max.z;
  }
}

box_face opposite(box_face face) {
  switch (face) {
  case box_face::min_x:
    return box_face::max_x;
  case box_face::max_x:
    return box_face::min_x;
  case box_face::min_y:
    return box_face::max_y;
  case box_face::max_y:
    return box_face::min_y;
  case box_face::min_z:
    return box_face::max_z;
  default:
    return box_face::min_z;
  }
}

} // namespace

vec2 box_point_on_screen(const view_2d& view, const vec3& p) {
  return view.to_screen_raised({p.x, p.y}, {p.x, p.y - p.z});
}

std::array<std::pair<vec2, vec2>, 12> box_edges_on_screen(const view_2d& view, const cull_box& box) {
  // Corner i takes the upper bound of x, y and z by its bits 0, 1 and 2.
  std::array<vec2, 8> at;
  for (size_t i = 0; i < at.size(); ++i)
    at[i] = box_point_on_screen(
        view, {i & 1 ? box.max.x : box.min.x, i & 2 ? box.max.y : box.min.y, i & 4 ? box.max.z : box.min.z});
  std::array<std::pair<vec2, vec2>, 12> out;
  size_t n = 0;
  for (size_t i = 0; i < at.size(); ++i)
    for (const size_t bit : {1u, 2u, 4u})
      if (!(i & bit))
        out[n++] = {at[i], at[i | bit]};
  return out;
}

vec3 box_face_centre(const cull_box& box, box_face face) {
  const vec3 mid = (box.min + box.max) * 0.5f;
  switch (face) {
  case box_face::min_x:
    return {box.min.x, mid.y, mid.z};
  case box_face::max_x:
    return {box.max.x, mid.y, mid.z};
  case box_face::min_y:
    return {mid.x, box.min.y, mid.z};
  case box_face::max_y:
    return {mid.x, box.max.y, mid.z};
  case box_face::min_z:
    return {mid.x, mid.y, box.min.z};
  case box_face::max_z:
    return {mid.x, mid.y, box.max.z};
  case box_face::none:
    break;
  }
  return mid;
}

std::optional<vec2> box_face_travel(const view_2d& view, const cull_box& box, box_face face) {
  if (face == box_face::none)
    return std::nullopt;
  cull_box grown = box;
  bound_of(grown, face) += 1.0f;
  const vec2 travel = box_point_on_screen(view, box_face_centre(grown, face)) -
      box_point_on_screen(view, box_face_centre(box, face));
  if (std::hypot(travel.x, travel.y) < 0.1f * view.zoom)
    return std::nullopt;
  return travel;
}

float box_drag_amount(vec2 travel, vec2 mouse_delta) {
  const float length_sq = travel.dot(travel);
  return length_sq > 0.0f ? mouse_delta.dot(travel) / length_sq : 0.0f;
}

cull_box drag_box_face(const cull_box& start, box_face face, float amount, float cell) {
  if (face == box_face::none)
    return start;
  cull_box out = start;
  const bool height = face == box_face::min_z || face == box_face::max_z;
  const float step = cell > 0.0f ? (height ? cell * 0.25f : cell) : 0.0f;
  float& bound = bound_of(out, face);
  bound += amount;
  if (step > 0.0f)
    bound = std::round(bound / step) * step;
  const float fixed = bound_of(out, opposite(face));
  const float least = step > 0.0f ? step : 1.0f;
  bound = is_max(face) ? std::max(bound, fixed + least) : std::min(bound, fixed - least);
  return out;
}

} // namespace bdg::genie
