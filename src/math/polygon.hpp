// MIT License © 2026 Binary Dice Games
/**
 * @file polygon.hpp
 * @brief Operations on rings of points (simple polygons) and segments, shared
 *        by shapes (`shape2d`), sketches and the occlusion map.
 */
#pragma once

#include "src/math/vec2.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

namespace bdg::genie {

/// @brief The point of segment @p a @p b nearest to @p p.
inline vec2 closest_point_on_segment(vec2 p, vec2 a, vec2 b) {
  const vec2 ab = b - a;
  const float len2 = ab.dot(ab);
  const float t = len2 > 0.0f ? std::clamp((p - a).dot(ab) / len2, 0.0f, 1.0f) : 0.0f;
  return a + ab * t;
}

/// @brief The squared distance from @p p to segment @p a @p b.
inline float segment_distance2(vec2 p, vec2 a, vec2 b) {
  const vec2 d = closest_point_on_segment(p, a, b) - p;
  return d.dot(d);
}

/// @brief Whether the ray from @p p toward +x crosses edge @p a @p b
///        (half-open, so a ray through a corner counts once).
inline bool ray_crosses_edge(vec2 p, vec2 a, vec2 b) {
  return ((a.y > p.y) != (b.y > p.y)) && (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x);
}

/// @brief Whether @p p is inside closed @p ring by the even-odd rule.
inline bool ring_contains(std::span<const vec2> ring, vec2 p) {
  bool inside = false;
  const std::size_t n = ring.size();
  for (std::size_t i = 0, j = n - 1; i < n; j = i++)
    if (ray_crosses_edge(p, ring[i], ring[j]))
      inside = !inside;
  return inside;
}

/// @brief The area of closed @p ring: positive when it turns from +x to +y
///        (clockwise on the y-down screen), negative the other way.
float signed_area(std::span<const vec2> ring);

/// @brief Whether two sides of closed @p ring cross or touch other than at a
///        corner they share.
bool ring_crosses_itself(std::span<const vec2> ring);

/// @brief Ear-clipping triangulation of a simple polygon (any winding).
///        Returns triangle corner triples (size multiple of 3); empty for
///        fewer than 3 points or a degenerate polygon.
std::vector<vec2> triangulate(const std::vector<vec2>& polygon);

/// @brief Splits a simple polygon into convex ones of at most @p max_corners
///        corners each. Empty where `triangulate()` is.
std::vector<std::vector<vec2>> convex_pieces(const std::vector<vec2>& polygon, std::size_t max_corners = 8);

} // namespace bdg::genie
