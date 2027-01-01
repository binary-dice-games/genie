// MIT License © 2026 Binary Dice Games
/// @file shape_gizmo.cpp
/// @brief Handles and drags of the shape gizmo (see shape_gizmo.hpp).
#include "src/imgui/shape_gizmo.hpp"

#include "src/scene/shape_fields.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace bdg::genie {

namespace {

bool has_points(shape_kind kind) {
  return kind == shape_kind::line || kind == shape_kind::polygon || kind == shape_kind::spline;
}

/// @brief One axis of a dragged box: new extent and centre.
void drag_side(int side, float to, bool about_centre, float& centre, float& extent) {
  if (side == 0)
    return;
  const float sign = static_cast<float>(side);
  if (about_centre) {
    extent = std::max(0.0f, 2.0f * sign * (to - centre));
    return;
  }
  const float opposite = centre - sign * std::max(0.0f, extent) * 0.5f;
  extent = std::max(0.0f, sign * (to - opposite));
  centre = opposite + sign * extent * 0.5f;
}

} // namespace

std::vector<shape_handle> shape_handles(const shape2d& shape, vec2 min_extent, bool fixed_start) {
  std::vector<shape_handle> out;
  const shape_params& p = shape.params();
  if (p.kind == shape_kind::box) {
    const vec2 half{std::max(0.0f, p.width) * 0.5f, std::max(0.0f, p.height) * 0.5f};
    const vec2 shown{std::max(half.x, min_extent.x), std::max(half.y, min_extent.y)};
    // Corners first: they win where handles meet.
    for (const auto& [x, y] : {std::pair{1, 1}, {-1, 1}, {-1, -1}, {1, -1}, {1, 0}, {0, 1}, {-1, 0}, {0, -1}}) {
      const vec2 dir{static_cast<float>(x), static_cast<float>(y)};
      out.push_back(
          {shape_part::edge,
           -1,
           x,
           y,
           p.offset + vec2{dir.x * half.x, dir.y * half.y},
           p.offset + vec2{dir.x * shown.x, dir.y * shown.y}});
    }
  } else if (p.kind == shape_kind::circle) {
    const float radius = std::max(0.0f, p.radius);
    out.push_back(
        {shape_part::radius,
         -1,
         0,
         0,
         p.offset + vec2{radius, 0.0f},
         p.offset + vec2{std::max(radius, min_extent.x), 0.0f}});
  }
  if (p.kind == shape_kind::point || p.kind == shape_kind::box || p.kind == shape_kind::circle)
    out.push_back({shape_part::centre, -1, 0, 0, p.offset, p.offset});
  if (!has_points(p.kind))
    return out;

  const int count = static_cast<int>(p.points.size());
  for (int i = fixed_start && !shape.closed() ? 1 : 0; i < count; ++i)
    out.push_back({shape_part::point, i, 0, 0, p.points[i], p.points[i]});
  if (count < 2 || p.points.size() >= kMaxShapePoints)
    return out;
  const int sections = shape.closed() ? count : count - 1;
  for (int i = 0; i < sections; ++i) {
    const vec2 a = p.points[i], b = p.points[(i + 1) % count];
    vec2 middle = (a + b) * 0.5f;
    if (p.kind == shape_kind::spline) { // on the curve
      const float from = shape.closest(a).distance;
      float to = shape.closest(b).distance;
      if (to <= from)
        to += i + 1 == count ? shape.length() : 0.0f;
      if (to > from)
        middle = shape.point_at((from + to) * 0.5f).point;
    }
    out.push_back({shape_part::section, i, 0, 0, middle, middle});
  }
  return out;
}

shape_params drag_shape(const shape_params& start, const shape_handle& handle, vec2 to, bool about_centre) {
  shape_params out = start;
  const auto index = static_cast<size_t>(std::max(0, handle.index));
  switch (handle.part) {
    case shape_part::edge:
      drag_side(handle.side_x, to.x, about_centre, out.offset.x, out.width);
      drag_side(handle.side_y, to.y, about_centre, out.offset.y, out.height);
      break;
    case shape_part::radius:
      out.radius = (to - start.offset).length();
      break;
    case shape_part::centre:
      out.offset = to;
      break;
    case shape_part::point:
      if (index < out.points.size())
        out.points[index] = to;
      break;
    case shape_part::section:
      if (index < out.points.size() && out.points.size() < kMaxShapePoints)
        out.points.insert(out.points.begin() + static_cast<std::ptrdiff_t>(index) + 1, to);
      break;
    case shape_part::none:
      break;
  }
  return out;
}

std::optional<shape_params> without_point(const shape_params& params, int index) {
  if (!has_points(params.kind) || index < 0 || static_cast<size_t>(index) >= params.points.size())
    return std::nullopt;
  const bool area = params.kind == shape_kind::polygon || (params.kind == shape_kind::spline && params.closed);
  if (params.points.size() <= (area ? 3u : 2u))
    return std::nullopt;
  shape_params out = params;
  out.points.erase(out.points.begin() + index);
  return out;
}

vec2 point_drawn_at(const std::function<vec2(vec2)>& project, vec2 from, vec2 screen) {
  constexpr float kStep = 0.01f;
  vec2 p = from;
  // Newton's method: one step for a flat view, a few with perspective.
  for (int i = 0; i < 12; ++i) {
    const vec2 off = screen - project(p);
    if (off.length() < 1e-3f)
      break;
    const vec2 du = (project(p + vec2{kStep, 0.0f}) - project(p - vec2{kStep, 0.0f})) * (0.5f / kStep);
    const vec2 dv = (project(p + vec2{0.0f, kStep}) - project(p - vec2{0.0f, kStep})) * (0.5f / kStep);
    const float det = du.x * dv.y - du.y * dv.x;
    const float size = du.dot(du) + dv.dot(dv);
    if (size < 1e-12f)
      break;
    vec2 step;
    if (std::abs(det) > 1e-3f * size)
      step = {(off.x * dv.y - off.y * dv.x) / det, (du.x * off.y - du.y * off.x) / det};
    else // edge on: along what shows, the shortest way
      step = {du.dot(off) / size, dv.dot(off) / size};
    p += step;
    if (step.length() < 1e-4f)
      break;
  }
  return p;
}

} // namespace bdg::genie
