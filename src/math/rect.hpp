// MIT License © 2026 Binary Dice Games
/**
 * @file rect.hpp
 * @brief Axis-aligned rectangle, used for AABBs and the quad-tree.
 */
#pragma once

#include <cmath>
#include <cstddef>

#include "src/math/vec2.hpp"

namespace bdg::genie {

/**
 * @brief Result of a rect/segment intersection test (`rect::intersect_ray`).
 * `in_point`/`out_point` are only meaningful when `hit` is true.
 */
struct ray_hit {
  bool hit = false;
  vec2 in_point;
  vec2 out_point;
};

/**
 * @brief An axis-aligned rectangle, defined by its min and max corners.
 */
struct rect {
  vec2 min;
  vec2 max;

  /// @brief True if this rect and `o` overlap or touch (edges included).
  bool intersects(const rect& o) const {
    return min.x <= o.max.x && max.x >= o.min.x && min.y <= o.max.y &&
           max.y >= o.min.y;
  }

  /// @brief True if `point` lies within this rect, boundary included.
  bool contains(vec2 point) const {
    return point.x >= min.x && point.x <= max.x && point.y >= min.y &&
           point.y <= max.y;
  }

  /// @brief Tests the segment from `origin` to `origin + dir` against this
  /// rect (the "slab method"), for line-of-sight checks against scene
  /// obstacles. `dir`'s length is the segment's reach — `dir` itself, not
  /// a normalized direction — so a hit past `origin + dir` is not
  /// reported. `dir` must be non-zero (undefined otherwise, same
  /// precondition as `vec2::normalized`).
  ray_hit intersect_ray(vec2 origin, vec2 dir) const {
    vec2 inv_dir{1.0f / dir.x, 1.0f / dir.y};
    float t1x = (min.x - origin.x) * inv_dir.x;
    float t2x = (max.x - origin.x) * inv_dir.x;
    float t1y = (min.y - origin.y) * inv_dir.y;
    float t2y = (max.y - origin.y) * inv_dir.y;

    float tmin = std::fmax(std::fmin(t1x, t2x), std::fmin(t1y, t2y));
    float tmax = std::fmin(std::fmax(t1x, t2x), std::fmax(t1y, t2y));

    if (tmax < std::fmax(tmin, 0.0f) || tmin > 1.0f) return {};

    float t_entry = std::fmax(tmin, 0.0f);
    float t_exit = std::fmin(tmax, 1.0f);
    return {true, origin + dir * t_entry, origin + dir * t_exit};
  }
};

// ── Batch operations ────────────────────────────────────────────────────
//
// The recurring case in the renderer/scene layers is testing one query
// rect (viewport, quad-tree node) against many candidate rects, or many
// points against one rect (hit-testing) — not testing two arbitrary lists
// pairwise — so these batch a fixed rect against a list rather than
// zipping two lists together.

} // namespace bdg::genie
